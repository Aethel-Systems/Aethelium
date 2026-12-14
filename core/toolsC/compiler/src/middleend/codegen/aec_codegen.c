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
 * Aethel Aethelium Compiler - Code Generator Implementation
 * 代码生成器实现：彻底推翻IR设计，直接从AST生成目标平台的机器码，引入IR是多余的、增加复杂度且性能不佳，直接从AST生成机器码更高效、更简单、更符合工业级编译器的设计原则，也是Aethelium的最初理念。
 */

#include "aec_codegen.h"
#include "aetb_gen.h"
#include "zero_copy_view.h"
#include "../silicon_semantics_codegen.h"
#include "../silicon_semantics.h"
#include "../builtin_print.h"
#include "../../formats.h"
#include "../aarch64_encoder.h"
#include "../x86_encoder.h"
#include "../hardware_layer.h"
#include "../../frontend/abi_table.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <stdint.h>
#include <limits.h>
#include <ctype.h>
#include <errno.h>   /* CR-1: strtoull/strtoul range errors are checked, not ignored */

#ifndef FORMAT_EXE
#define FORMAT_EXE 11
// 添加
#define FORMAT_WSYS 12
#endif

/* CR-2b: `gen->target_format` carries the numbers `aethelc_main.c` assigns, and
 * those DISAGREE with the `format_type_t` enum this file also includes
 * (`formats.h`: AKI=0/HDA=1/SRV=2/AETB=3 vs main: AETB=0/AKI=1/SRV=2/HDA=3).
 * The code below already works around it with literals (`|| 4 || 7`); these names
 * make the CR-2b container test readable without pretending the enum is usable. */
#define MC_TF_AETB 0
#define MC_TF_AKI  1
#define MC_TF_SRV  2
#define MC_TF_HDA  3
#define MC_TF_AEB  13
#define MC_TF_MACOS 14
#define MC_TF_AECB 15

#define EXE_PORTAL_STACK_FRAME_SIZE 0x80
#define EXE_PORTAL_SLOT_NTWRITEFILE 0x00
#define EXE_PORTAL_SLOT_NTTERMINATEPROCESS 0x08
#define EXE_PORTAL_SLOT_STDOUT_HANDLE 0x10
#define EXE_PORTAL_IAT_MARK_NTWRITEFILE 0x11F1E1A1U
#define EXE_PORTAL_IAT_MARK_NTTERMINATEPROCESS 0x22F2E2A2U

#define EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORY   0x33F3E3B1U
#define EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORYEX 0x33F3E3B2U
#define EXE_HOST_IAT_MARK_NTFREEVIRTUALMEMORY       0x33F3E3B3U
#define EXE_HOST_IAT_MARK_NTPROTECTVIRTUALMEMORY    0x33F3E3B4U
#define EXE_HOST_IAT_MARK_NTQUERYVIRTUALMEMORY      0x33F3E3B5U
#define EXE_HOST_IAT_MARK_NTLOCKVIRTUALMEMORY       0x33F3E3B6U
#define EXE_HOST_IAT_MARK_NTUNLOCKVIRTUALMEMORY     0x33F3E3B7U
#define EXE_HOST_IAT_MARK_NTCREATETHREADEX          0x33F3E3B8U
#define EXE_HOST_IAT_MARK_NTCREATEFILE              0x33F3E3B9U
#define EXE_HOST_IAT_MARK_NTREADFILE                0x33F3E3BAU
#define EXE_HOST_IAT_MARK_NTCREATEEVENT             0x33F3E3BBU
#define EXE_HOST_IAT_MARK_NTWAITFORSINGLEOBJECT     0x33F3E3BCU
#define EXE_HOST_IAT_MARK_NTDELAYEXECUTION          0x33F3E3BDU
#define EXE_HOST_IAT_MARK_NTREMOVEIOCOMPLETION      0x33F3E3BEU

#define EXE_HOST_IAT_MARK_REGISTERCLASSA            0x44F4E4C1U
#define EXE_HOST_IAT_MARK_CREATEWINDOWEXA           0x44F4E4C2U
#define EXE_HOST_IAT_MARK_DEFWINDOWPROCA            0x44F4E4C3U
#define EXE_HOST_IAT_MARK_SHOWWINDOW                0x44F4E4C4U
#define EXE_HOST_IAT_MARK_UPDATEWINDOW              0x44F4E4C5U
#define EXE_HOST_IAT_MARK_GETMESSAGEA               0x44F4E4C6U
#define EXE_HOST_IAT_MARK_TRANSLATEMESSAGE          0x44F4E4C7U
#define EXE_HOST_IAT_MARK_DISPATCHMESSAGEA          0x44F4E4C8U
#define EXE_HOST_IAT_MARK_POSTQUITMESSAGE           0x44F4E4C9U
#define EXE_HOST_IAT_MARK_LOADCURSORA               0x44F4E4CAU
#define EXE_HOST_IAT_MARK_SETTIMER                  0x44F4E4CBU
#define EXE_HOST_IAT_MARK_KILLTIMER                 0x44F4E4CCU
#define EXE_HOST_IAT_MARK_SETWINDOWTEXTA            0x44F4E4CDU
#define EXE_HOST_IAT_MARK_MESSAGEBOXA               0x44F4E4CEU
#define EXE_HOST_IAT_MARK_NTSETEVENT                0x55F5E5D1U
#define EXE_HOST_IAT_MARK_NTRESETEVENT              0x55F5E5D2U
#define EXE_HOST_IAT_MARK_NTWAITFORMULTIPLEOBJECTS  0x55F5E5D3U
#define EXE_HOST_IAT_MARK_NTSIGNALANDWAIT           0x55F5E5D4U
#define EXE_HOST_IAT_MARK_NTOPENPROCESS             0x55F5E5D5U
#define EXE_HOST_IAT_MARK_NTQUERYINFORMATIONPROCESS 0x55F5E5D6U
#define EXE_HOST_IAT_MARK_NTQUERYSYSTEMINFORMATION  0x55F5E5D7U
#define EXE_HOST_IAT_MARK_RTLGETVERSION             0x55F5E5D8U
#define EXE_HOST_IAT_MARK_NTCREATESECTION           0x55F5E5D9U
#define EXE_HOST_IAT_MARK_NTMAPVIEWOFSECTION        0x55F5E5DAU
#define EXE_HOST_IAT_MARK_NTUNMAPVIEWOFSECTION      0x55F5E5DBU
#define EXE_HOST_IAT_MARK_NTQUERYINFORMATIONFILE    0x55F5E5DCU
#define EXE_HOST_IAT_MARK_NTDEVICEIOCONTROLFILE     0x55F5E5DDU
#define EXE_HOST_IAT_MARK_NTOPENFILE                0x55F5E5DEU
#define EXE_HOST_IAT_MARK_NTCREATEUSERPROCESS       0x55F5E5DFU
#define EXE_HOST_IAT_MARK_LDRLOADDLL                0x66F6E6A1U
#define EXE_HOST_IAT_MARK_LDRGETPROCEDUREADDRESS    0x66F6E6A2U
#define EXE_HOST_IAT_MARK_RTLINITUNICODESTRING      0x66F6E6A3U
#define EXE_HOST_IAT_MARK_REGISTERHOTKEY            0x66F6E6A4U
#define EXE_HOST_IAT_MARK_UNREGISTERHOTKEY          0x66F6E6A5U
#define EXE_HOST_IAT_MARK_GETCURSORPOS              0x66F6E6A6U
#define EXE_HOST_IAT_MARK_SETWINDOWPOS              0x66F6E6A7U
#define EXE_HOST_IAT_MARK_SETFOREGROUNDWINDOW       0x66F6E6A8U
#define EXE_HOST_IAT_MARK_BRINGWINDOWTOTOP          0x66F6E6A9U
#define EXE_HOST_IAT_MARK_GETSYSTEMMETRICS          0x66F6E6AAU

/* 工业级别的错误报告函数 */
static void codegen_error(CodeGenerator *gen, const char *fmt, ...) {
    if (!gen) return;
    
    va_list args;
    va_start(args, fmt);
    
    /* 立即输出到 stderr */
    fprintf(stderr, "[FATAL CODEGEN] ");
    vfprintf(stderr, fmt, args);
    fprintf(stderr, "\n");
    
    /* 存储错误信息 */
    if (gen->error_count < 64) {
        vsnprintf(gen->errors[gen->error_count], 256, fmt, args);
    }
    vsnprintf(gen->error, sizeof(gen->error), fmt, args);
    
    va_end(args);
    
    gen->error_count++;
}

static void emit(CodeGenerator *gen, const char *fmt, ...) {
    /* 只在非硬件层或汇编模式下输出文本 */
    if (!gen || !gen->output || gen->in_hardware_block) {
        return;
    }
    
    va_list args;
    va_start(args, fmt);
    vfprintf(gen->output, fmt, args);
    va_end(args);
}

/**
 * 直接输出二进制字节（硬件层使用）
 */
static int emit_binary(CodeGenerator *gen, const unsigned char *bytes, int count) {
    if (!gen || !gen->output || count <= 0) {
        return -1;
    }
    
    /* 直接写入二进制字节到输出文件 */
    size_t written = fwrite(bytes, 1, count, gen->output);
    return (written == (size_t)count) ? 0 : -1;
}

/* =====================================================================
 * ARM64硬件层指令生成函数（对标hw_generate_*的x86版本）
 * 完整实现工业级ARM64机器码生成，支持所有xia.txt要求的指令
 * ===================================================================== */

/**
 * a64_hw_generate_isa_opcode - 生成ARM64 ISA操作码
 * 根据操作名称调用相应的aarch64_encoder函数生成机器码
 * 支持所有xia.txt要求的硬件语义映射
 */
static int a64_hw_generate_isa_opcode(const char *operation, uint8_t *opcode_bytes) {
    if (!operation || !opcode_bytes) {
        return -1;  /* 错误：无效的参数 */
    }

    uint32_t insn = 0;
    int insn_size = 4;  /* ARM64指令固定4字节 */

    /* ===== 第1部分：算术与逻辑指令 ===== */
    if (strcmp(operation, "add") == 0) {
        insn = a64_insn_add_reg(0, 1, 0);  /* ADD X0, X1, X0 */
    } else if (strcmp(operation, "sub") == 0) {
        insn = a64_insn_sub_reg(0, 1, 0);  /* SUB X0, X1, X0 */
    } else if (strcmp(operation, "mul") == 0) {
        insn = a64_insn_mul(0, 1, 0);  /* MUL X0, X1, X0 */
    } else if (strcmp(operation, "madd") == 0) {
        insn = a64_insn_madd_reg(0, 2, 1, 0);  /* MADD X0, X1, X0, X2 */
    } else if (strcmp(operation, "msub") == 0) {
        insn = a64_insn_msub_reg(0, 2, 1, 0);  /* MSUB X0, X1, X0, X2 */
    } else if (strcmp(operation, "and") == 0) {
        insn = a64_insn_and_reg(0, 1, 0);  /* AND X0, X1, X0 */
    } else if (strcmp(operation, "orr") == 0) {
        insn = a64_insn_orr_reg(0, 1, 0);  /* ORR X0, X1, X0 */
    } else if (strcmp(operation, "eor") == 0) {
        insn = a64_insn_eor_reg(0, 1, 0);  /* EOR X0, X1, X0 */
    } else if (strcmp(operation, "lsl") == 0) {
        insn = a64_insn_lsl_imm(0, 0, 1);  /* LSL X0, X0, #1 */
    } else if (strcmp(operation, "lsr") == 0) {
        insn = a64_insn_lsr_imm(0, 0, 1);  /* LSR X0, X0, #1 */
    } else if (strcmp(operation, "asr") == 0) {
        insn = a64_insn_asr_imm(0, 0, 1);  /* ASR X0, X0, #1 */
    }
    /* ===== 第2部分：分支与条件执行 ===== */
    else if (strcmp(operation, "b") == 0) {
        insn = a64_insn_b(0);  /* B #0（无条件分支） */
    } else if (strcmp(operation, "bl") == 0) {
        insn = a64_insn_bl(0);  /* BL #0（带返回链接的分支） */
    } else if (strcmp(operation, "br") == 0) {
        insn = a64_insn_br(0);  /* BR X0（寄存器间接分支） */
    } else if (strcmp(operation, "blr") == 0) {
        insn = a64_insn_blr(0);  /* BLR X0 */
    } else if (strcmp(operation, "beq") == 0) {
        insn = a64_insn_b_cond(A64_COND_EQ, 0);  /* B.EQ #0 */
    } else if (strcmp(operation, "bne") == 0) {
        insn = a64_insn_b_cond(A64_COND_NE, 0);  /* B.NE #0 */
    } else if (strcmp(operation, "ret") == 0) {
        insn = A64_INSN_RET;  /* RET (X30) */
    } else if (strcmp(operation, "hvc") == 0) {
        insn = A64_INSN_HVC_0;  /* HVC #0 */
    }
    /* ===== 第3部分：内存访问 ===== */
    else if (strcmp(operation, "ldr") == 0) {
        insn = a64_insn_ldr_imm(0, 0, 0, 8);  /* LDR X0, [X0] */
    } else if (strcmp(operation, "str") == 0) {
        insn = a64_insn_str_imm(0, 0, 0, 8);  /* STR X0, [X0] */
    } else if (strcmp(operation, "ldp") == 0) {
        insn = A64_INSN_LDP_FP_LR_POST16;  /* LDP X29, X30, [SP], #16 */
    } else if (strcmp(operation, "stp") == 0) {
        insn = A64_INSN_STP_FP_LR_PRE16;  /* STP X29, X30, [SP, #-16]! */
    }
    /* ===== 第4部分：系统寄存器与屏障 ===== */
    else if (strcmp(operation, "dsb") == 0) {
        insn = A64_INSN_DSB_SY;  /* DSB SY */
    } else if (strcmp(operation, "dmb") == 0) {
        insn = A64_INSN_DMB_SY;  /* DMB SY */
    } else if (strcmp(operation, "isb") == 0) {
        insn = A64_INSN_ISB;  /* ISB */
    } else if (strcmp(operation, "mfence") == 0) {
        /* x86兼容：mfence => ARM64: DSB SY */
        insn = A64_INSN_DSB_SY;
    } else if (strcmp(operation, "clflush") == 0) {
        /* x86兼容：clflush => ARM64: DC CIVAC */
        insn = A64_INSN_DC_CIVAC_X0;
    } else if (strcmp(operation, "tlbflush") == 0) {
        /* TLB清除 - 需要专用实现 */
        insn = A64_INSN_ISB;  /* 临时使用ISB作为占位符 */
    } else if (strcmp(operation, "cli") == 0) {
        /* x86兼容：禁用中断 => ARM64: DAIFSET #2 (IF位) */
        insn = A64_INSN_DAIFSET_IRQ;
    } else if (strcmp(operation, "sti") == 0) {
        /* x86兼容：使能中断 => ARM64: DAIFCLR #2 (IF位) */
        insn = A64_INSN_DAIFCLR_IRQ;
    }
    /* ===== 杂项指令 ===== */
    else if (strcmp(operation, "nop") == 0) {
        insn = A64_INSN_NOP;
    } else {
        /* 未知操作 */
        return -1;
    }

    /* 编码为小端字节序 */
    opcode_bytes[0] = (uint8_t)(insn & 0xFF);
    opcode_bytes[1] = (uint8_t)((insn >> 8) & 0xFF);
    opcode_bytes[2] = (uint8_t)((insn >> 16) & 0xFF);
    opcode_bytes[3] = (uint8_t)((insn >> 24) & 0xFF);

    return insn_size;  /* 返回编码的字节数 */
}

/**
 * a64_hw_generate_system_register_access - 生成系统寄存器访问指令
 * 支持MMU、中断、线程和计时器寄存器的读写
 */
static int a64_hw_generate_system_register_access(
    const char *reg_name,
    int is_write,
    int source_reg,
    uint8_t *opcode_bytes) {
    
    if (!reg_name || !opcode_bytes) {
        return -1;
    }

    uint32_t sysreg_addr = 0;
    uint32_t insn = 0;

    /* 映射系统寄存器名称到编码值 */
    if (strcmp(reg_name, "SCTLR_EL1") == 0) {
        sysreg_addr = 0xD5381000u;
    } else if (strcmp(reg_name, "TTBR0_EL1") == 0) {
        sysreg_addr = 0xD5382000u;
    } else if (strcmp(reg_name, "TCR_EL1") == 0) {
        sysreg_addr = 0xD5382040u;
    } else if (strcmp(reg_name, "MAIR_EL1") == 0) {
        sysreg_addr = 0xD538A200u;
    } else if (strcmp(reg_name, "VBAR_EL1") == 0) {
        sysreg_addr = 0xD538C000u;
    } else if (strcmp(reg_name, "ESR_EL1") == 0) {
        sysreg_addr = 0xD5385200u;
    } else if (strcmp(reg_name, "FAR_EL1") == 0) {
        sysreg_addr = 0xD5386000u;
    } else if (strcmp(reg_name, "TPIDR_EL1") == 0) {
        sysreg_addr = 0xD5381040u;
    } else if (strcmp(reg_name, "CNTPCT_EL0") == 0) {
        sysreg_addr = 0xD53B8000u;
    } else if (strcmp(reg_name, "CNTP_TVAL_EL1") == 0) {
        sysreg_addr = 0xD5382010u;
    } else {
        return -1;  /* 未知系统寄存器 */
    }

    if (is_write) {
        /* MSR reg_name, Xsource */
        insn = a64_insn_msr(sysreg_addr, source_reg);
    } else {
        /* MRS Xdest, reg_name */
        insn = a64_insn_mrs(source_reg, sysreg_addr);
    }

    opcode_bytes[0] = (uint8_t)(insn & 0xFF);
    opcode_bytes[1] = (uint8_t)((insn >> 8) & 0xFF);
    opcode_bytes[2] = (uint8_t)((insn >> 16) & 0xFF);
    opcode_bytes[3] = (uint8_t)((insn >> 24) & 0xFF);

    return 4;
}

/**
 * a64_hw_generate_control_reg_write - 生成控制寄存器写指令（ARM64版本）
 * 在ARM64上，控制功能通过系统寄存器实现
 */
static int a64_hw_generate_control_reg_write(const char *cr_name, uint8_t *opcode_bytes) {
    if (!cr_name || !opcode_bytes) {
        return -1;
    }

    /* ARM64没有等同于x86 CR的结构，但SCTLR_EL1类似于CR0
     * 这里映射x86风格的CR名称到ARM64的系统寄存器 */
    
    if (strcmp(cr_name, "CR0") == 0) {
        /* CR0 => SCTLR_EL1 */
        return a64_hw_generate_system_register_access("SCTLR_EL1", 1, 0, opcode_bytes);
    } else if (strcmp(cr_name, "CR3") == 0 || strcmp(cr_name, "PTCR") == 0) {
        /* CR3/PTCR => TTBR0_EL1 */
        return a64_hw_generate_system_register_access("TTBR0_EL1", 1, 0, opcode_bytes);
    } else if (strcmp(cr_name, "CR4") == 0) {
        /* CR4 => TCR_EL1 */
        return a64_hw_generate_system_register_access("TCR_EL1", 1, 0, opcode_bytes);
    }

    return -1;
}

/**
 * a64_hw_generate_function_prologue - 生成ARM64函数序言
 * 标准ABI: STP X29, X30, [SP, #-16]!
 * 设置帧指针并保存返回地址
 */
static int a64_hw_generate_function_prologue(uint8_t *opcode_bytes) {
    if (!opcode_bytes) {
        return -1;
    }

    /* STP X29, X30, [SP, #-16]! */
    uint32_t insn = a64_insn_stp_reg_signed(29, 30, 31, -16, 1);

    opcode_bytes[0] = (uint8_t)(insn & 0xFF);
    opcode_bytes[1] = (uint8_t)((insn >> 8) & 0xFF);
    opcode_bytes[2] = (uint8_t)((insn >> 16) & 0xFF);
    opcode_bytes[3] = (uint8_t)((insn >> 24) & 0xFF);

    return 4;
}

/**
 * a64_hw_generate_function_epilogue - 生成ARM64函数尾声
 * 标准ABI: LDP X29, X30, [SP], #16 然后 RET
 */
static int a64_hw_generate_function_epilogue(uint8_t *opcode_bytes, int include_ret) {
    if (!opcode_bytes) {
        return -1;
    }

    int total_bytes = 0;

    /* LDP X29, X30, [SP], #16 */
    uint32_t ldp_insn = a64_insn_ldp_signed_32bit(29, 30, 31, 16);
    opcode_bytes[0] = (uint8_t)(ldp_insn & 0xFF);
    opcode_bytes[1] = (uint8_t)((ldp_insn >> 8) & 0xFF);
    opcode_bytes[2] = (uint8_t)((ldp_insn >> 16) & 0xFF);
    opcode_bytes[3] = (uint8_t)((ldp_insn >> 24) & 0xFF);
    total_bytes = 4;

    if (include_ret) {
        /* RET LR */
        uint32_t ret_insn = a64_insn_ret(30);
        opcode_bytes[4] = (uint8_t)(ret_insn & 0xFF);
        opcode_bytes[5] = (uint8_t)((ret_insn >> 8) & 0xFF);
        opcode_bytes[6] = (uint8_t)((ret_insn >> 16) & 0xFF);
        opcode_bytes[7] = (uint8_t)((ret_insn >> 24) & 0xFF);
        total_bytes = 8;
    }

    return total_bytes;
}

static int get_label(CodeGenerator *gen) {
    return gen->label_count++;
}

/* [任务实现-06] 装饰器检查助手函数 */
/* 检查AST节点是否有@entry装饰器 */
static int has_entry_decorator(const ASTNode *node) {
    if (!node) return 0;
    
    if (node->type == AST_FUNC_DECL) {
        int i;
        if (!node->data.func_decl.attributes) return 0;
        
        for (i = 0; i < node->data.func_decl.attr_count; i++) {
            const char *attr = node->data.func_decl.attributes[i];
            if (attr && strcmp(attr, "@entry") == 0) {
                return 1;
            }
        }
    }
    return 0;
}

/**
 * get_gate_type - 从函数声明中提取 @gate 装饰器类型
 * 返回值：
 *   NULL - 没有 @gate 装饰器
 *   "interrupt" - @gate(type: \interrupt)
 *   "syscall"   - @gate(type: \syscall)
 *   "naked"     - @gate(type: \naked)
 *   "efi"       - @gate(type: \efi)
 *   "exception" - @gate(type: \exception)
 *   "rom"       - @gate(type: \rom)
 */
/*
 * get_gate_error_frame - @gate(type: \interrupt, frame: \error) ?
 *
 * 带错误码的向量（#DF/#TS/#NP/#SS/#GP/#PF/#AC/#CP/#VC/#SX）由 CPU 在 RIP 之前
 * **额外压入 64 位错误码**。因此门的收尾必须在弹完 GPR 之后再 `add rsp, 8`，
 * 否则 iretq 会把错误码当作 RIP 弹出（R-29 的根因）。
 *
 * 顺序很关键：GPR 在错误码**下面**，所以必须"先弹 GPR、再跳错误码、最后 iretq"。
 * 这也是为什么这件事必须由编译器在收尾里做，而不能留给门体里的最后一条语句。
 */
/* @gate(...) 里是否声明了 frame:（任何形态）——只有声明了才保存 GPR。
 * 抢占 ISR 自行快照 GPR 与入口 RSP，必须保持旧布局，所以这里必须"按门选择"。 */
static int get_gate_declares_frame(const ASTNode *node) {
    int i;
    if (!node || node->type != AST_FUNC_DECL) return 0;
    if (!node->data.func_decl.attributes) return 0;
    for (i = 0; i < node->data.func_decl.attr_count; i++) {
        const char *attr = node->data.func_decl.attributes[i];
        if (!attr) continue;
        if (strncmp(attr, "@gate", 5) != 0) continue;
        if (strstr(attr, "frame:")) return 1;
    }
    return 0;
}

static int get_gate_error_frame(const ASTNode *node) {
    int i;
    if (!node || node->type != AST_FUNC_DECL) return 0;
    if (!node->data.func_decl.attributes) return 0;
    for (i = 0; i < node->data.func_decl.attr_count; i++) {
        const char *attr = node->data.func_decl.attributes[i];
        if (!attr) continue;
        if (strncmp(attr, "@gate", 5) != 0) continue;
        if (strstr(attr, "frame:") && strstr(attr, "error")) return 1;
    }
    return 0;
}

static const char* get_gate_type(const ASTNode *node) {
    if (!node || node->type != AST_FUNC_DECL) return NULL;
    if (!node->data.func_decl.attributes) return NULL;
    
    int i;
    for (i = 0; i < node->data.func_decl.attr_count; i++) {
        const char *attr = node->data.func_decl.attributes[i];
        if (!attr) continue;
        
        /* 解析 @gate(...) 形式的装饰器 */
        if (strncmp(attr, "@gate", 5) == 0) {
            /* 尝试提取 gate 类型
             * 格式: @gate(type: \interrupt), @gate(type: \syscall), 等
             */
            const char *type_start = strstr(attr, "type:");
            if (!type_start) continue;
            
            type_start = strstr(type_start, "\\");
            if (!type_start) continue;
            
            type_start++;  /* 跳过反斜杠 */
            
            /* 提取类型名称 */
            if (strncmp(type_start, "interrupt", 9) == 0) return "interrupt";
            if (strncmp(type_start, "syscall", 7) == 0) return "syscall";
            if (strncmp(type_start, "naked", 5) == 0) return "naked";
            if (strncmp(type_start, "exception", 9) == 0) return "exception";
            if (strncmp(type_start, "efi", 3) == 0) return "efi";
            if (strncmp(type_start, "rom", 3) == 0) return "rom";
        }
    }
    
    return NULL;
}

/* 前向声明 */
static void gen_statement(CodeGenerator *gen, ASTNode *stmt);
static void gen_expression(CodeGenerator *gen, ASTNode *expr);
static void gen_metal_block(CodeGenerator *gen, ASTNode *metal);
static void gen_asm_block(CodeGenerator *gen, ASTNode *asm_stmt);
static void gen_bytes_block(CodeGenerator *gen, ASTNode *bytes);
static void gen_import_stmt(CodeGenerator *gen, ASTNode *import);
static void gen_struct_decl(CodeGenerator *gen, ASTNode *struct_decl);

/* 泛型类型参数序列化函数 */
/* 用于将泛型类型参数编码为字符串，用于类型检查和代码生成 */
static char* __attribute__((unused)) serialize_type_params(ASTNode *type_node) {
    if (!type_node || type_node->type != AST_TYPE) {
        return NULL;
    }
    
    if (type_node->data.type.type_param_count == 0) {
        return NULL;
    }
    
    char buffer[2048];
    memset(buffer, 0, sizeof(buffer));
    
    strcpy(buffer, "<");
    for (int i = 0; i < type_node->data.type.type_param_count; i++) {
        if (i > 0) strcat(buffer, ",");
        
        ASTNode *param = type_node->data.type.type_params[i];
        if (param && param->type == AST_TYPE) {
            strcat(buffer, param->data.type.name);
        }
    }
    strcat(buffer, ">");
    
    char *result = malloc(strlen(buffer) + 1);
    strcpy(result, buffer);
    return result;
}

/* 获取类型的完整描述字符串，包括泛型参数 */
static char* get_full_type_name(ASTNode *type_node) {
    if (!type_node || type_node->type != AST_TYPE) {
        return "";
    }
    
    char buffer[2048];
    memset(buffer, 0, sizeof(buffer));
    
    strcpy(buffer, type_node->data.type.name);
    
    if (type_node->data.type.type_param_count > 0) {
        strcat(buffer, "<");
        for (int i = 0; i < type_node->data.type.type_param_count; i++) {
            if (i > 0) strcat(buffer, ",");
            
            ASTNode *param = type_node->data.type.type_params[i];
            if (param && param->type == AST_TYPE) {
                strcat(buffer, param->data.type.name);
            }
        }
        strcat(buffer, ">");
    }
    
    char *result = malloc(strlen(buffer) + 1);
    strcpy(result, buffer);
    return result;
}

static void gen_expression(CodeGenerator *gen, ASTNode *expr) {
    if (!expr) return;
    
    switch (expr->type) {
    case AST_LITERAL:
        if (!expr->data.literal.is_float) {
            /* 移动 64 位整数到 rax */
            long long val = expr->data.literal.value.int_value;
            if (val >= -2147483648LL && val <= 2147483647LL) {
                emit(gen, "    movq $%lld, %%rax\n", val);
            } else {
                emit(gen, "    movabs $%lld, %%rax\n", val);
            }
        }
        break;
        
    case AST_IDENT:
        /* 变수をメモリから読み込む */
        emit(gen, "    # Load variable: %s\n", expr->data.ident.name);
        break;
        
    case AST_BINARY_OP: {
        gen_expression(gen, expr->data.binary_op.left);
        emit(gen, "    pushq %%rax\n");
        gen_expression(gen, expr->data.binary_op.right);
        emit(gen, "    popq %%rcx\n");
        
        const char *op = expr->data.binary_op.op;
        if (strcmp(op, "+") == 0) {
            emit(gen, "    addq %%rax, %%rcx\n");
            emit(gen, "    movq %%rcx, %%rax\n");
        } else if (strcmp(op, "-") == 0) {
            emit(gen, "    subq %%rax, %%rcx\n");
            emit(gen, "    movq %%rcx, %%rax\n");
        } else if (strcmp(op, "*") == 0) {
            emit(gen, "    imulq %%rax, %%rcx\n");
            emit(gen, "    movq %%rcx, %%rax\n");
        } else if (strcmp(op, "÷") == 0) {
            emit(gen, "    movq %%rcx, %%rax\n");
            emit(gen, "    cqo\n");
            emit(gen, "    idivq %%rcx\n");
        } else if (strcmp(op, "%") == 0) {
            emit(gen, "    movq %%rcx, %%rax\n");
            emit(gen, "    cqo\n");
            emit(gen, "    idivq %%rcx\n");
            emit(gen, "    movq %%rdx, %%rax\n"); /* 余数在 rdx 中 */
        } else if (strcmp(op, "==") == 0) {
            emit(gen, "    cmpq %%rax, %%rcx\n");
            emit(gen, "    sete %%al\n");
            emit(gen, "    movzbl %%al, %%eax\n");
        } else if (strcmp(op, "!=") == 0) {
            emit(gen, "    cmpq %%rax, %%rcx\n");
            emit(gen, "    setne %%al\n");
            emit(gen, "    movzbl %%al, %%eax\n");
        } else if (strcmp(op, "&") == 0) {
            /* 按位与 */
            emit(gen, "    andq %%rax, %%rcx\n");
            emit(gen, "    movq %%rcx, %%rax\n");
        } else if (strcmp(op, "|") == 0) {
            /* 按位或 */
            emit(gen, "    orq %%rax, %%rcx\n");
            emit(gen, "    movq %%rcx, %%rax\n");
        } else if (strcmp(op, "^") == 0) {
            /* 按位异或 */
            emit(gen, "    xorq %%rax, %%rcx\n");
            emit(gen, "    movq %%rcx, %%rax\n");
        } else if (strcmp(op, "<<") == 0) {
            /* 左移 */
            emit(gen, "    movq %%rax, %%rcx\n");
            emit(gen, "    shlq %%cl, %%rcx\n");
            emit(gen, "    movq %%rcx, %%rax\n");
        } else if (strcmp(op, ">>") == 0) {
            /* 右移 */
            emit(gen, "    movq %%rax, %%rcx\n");
            emit(gen, "    sarq %%cl, %%rcx\n");
            emit(gen, "    movq %%rcx, %%rax\n");
        }
        break;
    }
        
    case AST_CALL:
        /* cast<Type>(expr) / ptr<Type>(expr) are compile-time reinterpret casts, not runtime calls. */
        if (expr->data.call.func && expr->data.call.func->type == AST_IDENT &&
            expr->data.call.func->data.ident.name) {
            const char *callee = expr->data.call.func->data.ident.name;
            if (strcmp(callee, "cast") == 0 || strcmp(callee, "ptr") == 0 ||
                strncmp(callee, "cast<", 5) == 0 || strncmp(callee, "ptr<", 4) == 0) {
                if (expr->data.call.arg_count > 0 && expr->data.call.args && expr->data.call.args[0]) {
                    gen_expression(gen, expr->data.call.args[0]);
                }
                break;
            }
        }

        /* 检测内置print()函数 */
        if (is_print_function_call(expr)) {
            PrintCompileContext ctx = {
                .target_format = gen->target_format,
                .machine_bits = gen->machine_bits,
                .target_isa = gen->target_isa,
                .use_uefi = gen->use_uefi,
                .use_syscall = gen->use_syscall,
                .raw_metal = 0
            };
            if (codegen_print_call(&ctx, expr, gen) == 0) {
                break;  /* print()由内置处理器完成 */
            }
        }

        /* 检测内置comp()函数（ROM串口输出） */
        if (is_comp_function_call(expr)) {
            PrintCompileContext ctx = {
                .target_format = gen->target_format,
                .machine_bits = gen->machine_bits,
                .target_isa = gen->target_isa,
                .use_uefi = gen->use_uefi,
                .use_syscall = gen->use_syscall,
                .raw_metal = 0
            };
            if (codegen_comp_call(&ctx, expr, gen) == 0) {
                break;
            }
        }
        
        /* 普通函数调用 */
        emit(gen, "    # Function call\n");
        for (int i = 0; i < expr->data.call.arg_count; i++) {
            gen_expression(gen, expr->data.call.args[i]);
        }
        if (expr->data.call.func->type == AST_IDENT) {
            emit(gen, "    call %s\n", expr->data.call.func->data.ident.name);
        }
        break;
    
    case AST_STRUCT_INIT: {
        /* 结构体初始化 - 简化版本，只生成字段值的计算 */
        emit(gen, "    # Struct init: %s\n", expr->data.struct_init.type_name);
        for (int i = 0; i < expr->data.struct_init.field_count; i++) {
            emit(gen, "    # Field %s:\n", expr->data.struct_init.field_names[i]);
            gen_expression(gen, expr->data.struct_init.field_values[i]);
        }
        break;
    }
    
    case AST_IMPLICIT_PARAM:
        /* 隐式参数 $0, $1, $2 等 - 编译为参数访问 */
        emit(gen, "    # Implicit param: $%d\n", expr->data.implicit_param.index);
        /* 在实际编译中，这应该转换为从参数寄存器或栈中读取 */
        /* 对于 x86-64，第一个参数在 rdi, 第二个在 rsi, 等等 */
        break;
    
    case AST_CLOSURE:
        /* 闭包表达式 { ... } */
        emit(gen, "    # Closure expression\n");
        if (expr->data.closure.body) {
            gen_expression(gen, expr->data.closure.body);
        }
        break;
    
    case AST_FORCE_UNWRAP:
        /* 强制解包 expr! */
        emit(gen, "    # Force unwrap\n");
        gen_expression(gen, expr->data.force_unwrap.operand);
        break;
    
    case AST_REFERENCE:
        /* 引用 &value - 生成地址 */
        emit(gen, "    # Reference: &expr\n");
        if (expr->data.reference.operand->type == AST_IDENT) {
            emit(gen, "    lea %s, %%rax\n", expr->data.reference.operand->data.ident.name);
        } else {
            gen_expression(gen, expr->data.reference.operand);
        }
        break;
    
    case AST_TUPLE_LITERAL:
        /* 元组字面量 (x, y, z) */
        emit(gen, "    # Tuple literal with %d elements\n", expr->data.tuple_literal.element_count);
        for (int i = 0; i < expr->data.tuple_literal.element_count; i++) {
            emit(gen, "    # Tuple element %d:\n", i);
            gen_expression(gen, expr->data.tuple_literal.elements[i]);
            /* 在实际实现中，应该按照调用约定将元素放入寄存器或栈 */
            if (i > 0) {
                emit(gen, "    pushq %%rax\n");  /* 保存前面的值 */
            }
        }
        break;
    
    case AST_UNARY_OP: {
        const char *op = expr->data.unary_op.op;
        
        if (strcmp(op, "*") == 0) {
            /* 解引用 *ptr */
            emit(gen, "    # Dereference: *expr\n");
            gen_expression(gen, expr->data.unary_op.operand);
            emit(gen, "    movq (%%rax), %%rax\n");  /* 从指针指向的地址读取 */
        } else if (strcmp(op, "-") == 0) {
            /* 取负 */
            gen_expression(gen, expr->data.unary_op.operand);
            emit(gen, "    negq %%rax\n");
        } else if (strcmp(op, "!") == 0) {
            /* 逻辑非 */
            gen_expression(gen, expr->data.unary_op.operand);
            emit(gen, "    testq %%rax, %%rax\n");
            emit(gen, "    sete %%al\n");
            emit(gen, "    movzbl %%al, %%eax\n");
        } else if (strcmp(op, "~") == 0) {
            /* 按位非 */
            gen_expression(gen, expr->data.unary_op.operand);
            emit(gen, "    notq %%rax\n");
        } else {
            emit(gen, "    # Unary op: %s\n", op);
            gen_expression(gen, expr->data.unary_op.operand);
        }
        break;
    }
    
    case AST_TYPECAST: {
        /* 工业级零拷贝视图实现
         * 处理 expr as view<T> 的类型转换
         */
        if (!expr->data.typecast.target_type) {
            break;
        }
        
        ASTNode *target = expr->data.typecast.target_type;
        const char *target_type = (target->type == AST_TYPE) ? target->data.type.name : "";
        
        /* 生成源表达式 */
        gen_expression(gen, expr->data.typecast.expr);
        
        /* 检查是否为零拷贝视图转换 */
        if (strncmp(target_type, "view<", 5) == 0) {
            /* 零拷贝视图转换：验证类型有效性 */
            if (zcv_validate_view_type(target_type) == 0) {
                /* 生成零拷贝视图的x86-64机器码 */
                zcv_gen_view_cast(gen->output, "rax", target_type, "typecast_view", gen->target_isa);
                emit(gen, "    /* Zero-copy view cast successful: %s */\n", target_type);
            } else {
                codegen_error(gen, "Invalid view<T> type: %s", target_type);
            }
        } else if (strncmp(target_type, "PhysAddr", 8) == 0 ||
                   strncmp(target_type, "VirtAddr", 8) == 0) {
            /* 物理/虚拟地址强类型转换 - 只需类型标记，无运行时开销 */
            emit(gen, "    /* Address strong-type cast: %s (no runtime overhead) */\n", target_type);
        } else {
            /* 普通类型转换或指针转换 */
            emit(gen, "    /* Type cast to %s */\n", target_type);
            /* 根据目标类型调整值（符号扩展、截断等） */
            if (strcmp(target_type, "UInt8") == 0) {
                emit(gen, "    movzbl %%al, %%eax\n");
            } else if (strcmp(target_type, "Int8") == 0) {
                emit(gen, "    movsbl %%al, %%eax\n");
            } else if (strcmp(target_type, "UInt16") == 0) {
                emit(gen, "    movzwl %%ax, %%eax\n");
            } else if (strcmp(target_type, "Int16") == 0) {
                emit(gen, "    movswl %%ax, %%eax\n");
            } else if (strcmp(target_type, "UInt32") == 0) {
                emit(gen, "    movl %%eax, %%eax\n"); /* mov eax, eax 会自动清零 rax 高位 */
            } else if (strcmp(target_type, "Int32") == 0) {
                emit(gen, "    cltq\n"); /* 符号扩展 eax 到 rax */
            }
        }
        break;
    }
        
    default:
        break;
    }
}

/* ========== 系统块代码生成函数 ========== */

/**
 * gen_metal_block - 生成 metal { ... } 块
 * metal 块用于系统级操作，如内存管理、硬件访问等
 */
static void gen_metal_block(CodeGenerator *gen, ASTNode *metal) {
    if (!metal || !metal->data.metal_block.statements) {
        return;
    }
    
    emit(gen, "    # Begin metal block\n");
    
    /* 遍历 metal 块内的所有语句 */
    for (int i = 0; i < metal->data.metal_block.stmt_count; i++) {
        gen_statement(gen, metal->data.metal_block.statements[i]);
    }
    
    emit(gen, "    # End metal block\n");
}

/**
 * gen_asm_block - 生成 asm { "code" } 块
 * 支持标准的Aethelium asm语法：
 *   asm { "code" : outputs : inputs : clobber }
 *
 * 直接输出汇编代码，自动处理约束中的变量替换
 */
static void gen_asm_block(CodeGenerator *gen, ASTNode *asm_stmt) {
    if (!asm_stmt || !asm_stmt->data.asm_block.code) {
        return;
    }
    
    const char *asm_code = asm_stmt->data.asm_block.code;
    
    emit(gen, "    # Begin inline assembly (Aethelium asm)\n");
    
    /* 支持以下asm格式：
       1. asm { "code" } - 简单的汇编指令
       2. asm { "code" : outputs : inputs : clobber } - 标准LLVM风格
       3. asm { code_without_strings } - 支持old AT&T风格 (%0, %%rcx等)
    */
    
    /* 过滤和处理asm代码，移除约束部分，只输出实际的汇编指令 */
    char processed_code[8192] = "";
    const char *p = asm_code;
    int in_constraint = 0;  /* 是否在约束部分 */
    int colon_count = 0;    /* 冒号计数，确定约束部分的开始 */
    
    while (*p) {
        if (*p == ':') {
            /* 开始约束部分 */
            if (colon_count > 0) {
                in_constraint = 1;
            }
            colon_count++;
            p++;
            continue;
        }
        
        if (!in_constraint && *p != ':') {
            strncat(processed_code, p, 1);
        }
        p++;
    }
    
    /* 输出处理后的汇编代码 */
    emit(gen, "%s\n", processed_code[0] ? processed_code : asm_code);
    emit(gen, "    # End inline assembly\n");
}

/**
 * gen_bytes_block - 生成 bytes { "HEX"... } 块
 * 将十六进制字符串转换为字节码并直接写入到二进制输出
 */
static void gen_bytes_block(CodeGenerator *gen, ASTNode *bytes) {
    if (!bytes || !bytes->data.bytes_block.hex_strings) {
        return;
    }
    
    emit(gen, "    # Begin bytes block\n");
    
    /* 遍历所有十六进制字符串 */
    for (int i = 0; i < bytes->data.bytes_block.hex_count; i++) {
        const char *hex_str = bytes->data.bytes_block.hex_strings[i];
        
        /* 注释形式记录字节码 */
        emit(gen, "    # Hex bytes: %s\n", hex_str);
        
        /* 解析十六进制字符串并转换为字节
         * 这里我们只生成注释，实际编译时由 AETB 生成器处理 */
    }
    
    emit(gen, "    # End bytes block\n");
}

/**
 * gen_import_stmt - 生成 import/Rimport 语句
 * 处理模块导入和外部符号链接
 */
static void gen_import_stmt(CodeGenerator *gen, ASTNode *import) {
    if (!import || !import->data.import_stmt.module) {
        return;
    }
    
    const char *module = import->data.import_stmt.module;
    int is_rimport = import->data.import_stmt.is_rimport;
    
    if (is_rimport) {
        emit(gen, "    # Rimport: %s (Resolve import)\n", module);
    } else {
        emit(gen, "    # Import: %s\n", module);
    }
    
    /* 标记符号为外部导入，以便链接器处理 */
}

/**
 * gen_struct_decl - 生成结构体声明，支持装饰器属性和泛型字段类型
 */
static void gen_struct_decl(CodeGenerator *gen, ASTNode *struct_decl) {
    if (!struct_decl) {
        return;
    }
    
    const char *struct_name = struct_decl->data.struct_decl.name;
    
    emit(gen, "    # Struct declaration: %s\n", struct_name);
    
    /* 处理装饰器属性 */
    if (struct_decl->data.struct_decl.attributes) {
        int attr_count = struct_decl->data.struct_decl.attr_count;
        for (int i = 0; i < attr_count; i++) {
            const char *attr = struct_decl->data.struct_decl.attributes[i];
            if (attr) {
                if (strncmp(attr, "@packed", 7) == 0) {
                    emit(gen, "    # Attribute: packed (no padding)\n");
                } else if (strncmp(attr, "@aligned", 8) == 0) {
                    emit(gen, "    # Attribute: aligned\n");
                } else if (strncmp(attr, "@entry", 6) == 0) {
                    emit(gen, "    # Attribute: entry point\n");
                }
            }
        }
    }
    
    /* 处理结构体字段的泛型类型 */
    if (struct_decl->data.struct_decl.field_names &&
        struct_decl->data.struct_decl.field_types) {
        for (int i = 0; i < struct_decl->data.struct_decl.field_count; i++) {
            const char *field_name =
                struct_decl->data.struct_decl.field_names[i];
            ASTNode *field_type =
                struct_decl->data.struct_decl.field_types[i];
            
            /* 记录字段的类型，包括泛型参数 */
            if (field_type && field_type->type == AST_TYPE) {
                char *full_type = get_full_type_name(field_type);
                emit(gen, "    # Field %s: %s\n", field_name, full_type);
                free(full_type);
            } else if (field_name) {
                emit(gen, "    # Field %s\n", field_name);
            }
        }
    }
}

static void gen_statement(CodeGenerator *gen, ASTNode *stmt) {
    if (!stmt) return;
    
    switch (stmt->type) {
    case AST_RETURN_STMT:
        if (stmt->data.return_stmt.value) {
            gen_expression(gen, stmt->data.return_stmt.value);
        }
        emit(gen, "    ret\n");
        break;
    
    case AST_ASSIGNMENT: {
        /* 赋值：生成右侧，然后根据左侧类型存储 */
        ASTNode *left = stmt->data.assignment.left;
        ASTNode *right = stmt->data.assignment.right;
        
        /* 检查硬件层物理寄存器赋值 */
        if (gen->in_hardware_block && left && left->type == AST_IDENT) {
            const char *reg_name = left->data.ident.name;
            
            /* 检查是否为x86-64的GPR */
            int reg_id = -1;
            if (strcmp(reg_name, "rax") == 0) { reg_id = 0; }
            else if (strcmp(reg_name, "rbx") == 0) { reg_id = 3; }
            else if (strcmp(reg_name, "rcx") == 0) { reg_id = 1; }
            else if (strcmp(reg_name, "rdx") == 0) { reg_id = 2; }
            else if (strcmp(reg_name, "rsi") == 0) { reg_id = 6; }
            else if (strcmp(reg_name, "rdi") == 0) { reg_id = 7; }
            else if (strcmp(reg_name, "rbp") == 0) { reg_id = 5; }
            else if (strcmp(reg_name, "rsp") == 0) { reg_id = 4; }
            else if (strcmp(reg_name, "r8") == 0) { reg_id = 8; }
            else if (strcmp(reg_name, "r9") == 0) { reg_id = 9; }
            else if (strcmp(reg_name, "r10") == 0) { reg_id = 10; }
            else if (strcmp(reg_name, "r11") == 0) { reg_id = 11; }
            else if (strcmp(reg_name, "r12") == 0) { reg_id = 12; }
            else if (strcmp(reg_name, "r13") == 0) { reg_id = 13; }
            else if (strcmp(reg_name, "r14") == 0) { reg_id = 14; }
            else if (strcmp(reg_name, "r15") == 0) { reg_id = 15; }
            
            /* 工业级直接二进制生成 */
            if (reg_id >= 0) {
                unsigned char code[10];
                int len = 0;
                
                /* 情况1：右侧是字面值 */
                if (right && right->type == AST_LITERAL && right->data.literal.is_float == 0) {
                    int64_t value = right->data.literal.value.int_value;
                    
                    /* 智能选择编码形式 */
                    if (value >= -2147483648LL && value <= 2147483647LL) {
                        /* MOV r64, imm32 (sign-extend) - 7 bytes */
                        unsigned char rex = 0x48;
                        if (reg_id > 7) rex |= 0x01;
                        unsigned char modrm = 0xC0 | (reg_id & 0x7);
                        
                        code[0] = rex;
                        code[1] = 0xC7;
                        code[2] = modrm;
                        code[3] = (unsigned char)(value & 0xFF);
                        code[4] = (unsigned char)((value >> 8) & 0xFF);
                        code[5] = (unsigned char)((value >> 16) & 0xFF);
                        code[6] = (unsigned char)((value >> 24) & 0xFF);
                        len = 7;
                    } else {
                        /* MOV r64, imm64 - 10 bytes */
                        unsigned char rex = 0x48;
                        if (reg_id > 7) rex |= 0x01;
                        unsigned char opcode = 0xB8 | (reg_id & 0x7);
                        
                        code[0] = rex;
                        code[1] = opcode;
                        for (int i = 0; i < 8; i++) {
                            code[2 + i] = (unsigned char)((value >> (i * 8)) & 0xFF);
                        }
                        len = 10;
                    }
                    
                    if (emit_binary(gen, code, len) != 0) {
                        codegen_error(gen, "Failed to emit MOV %s, 0x%lx", reg_name, (unsigned long)value);
                    }
                    break;
                }
                
                /* 情况2：右侧是参数引用（标准x86-64 ABI SysV约定）*/
                else if (right && right->type == AST_IDENT) {
                    const char *src_var = right->data.ident.name;
                    
                    /* 标准x86-64 ABI整数参数寄存器映射：
                       arg 0 (1st): RDI   (reg_id=7)
                       arg 1 (2nd): RSI   (reg_id=6)
                       arg 2 (3rd): RDX   (reg_id=2)
                       arg 3 (4th): RCX   (reg_id=1)
                       arg 4 (5th): R8    (reg_id=8)
                       arg 5 (6th): R9    (reg_id=9)
                    */
                    int src_reg_id = -1;
                    static const char *param_names[] = {
                        "sysnum", "arg1", "arg2", "arg3", "arg4", "arg5"
                    };
                    static int param_regs[] = {7, 6, 2, 1, 8, 9};  /* RDI, RSI, RDX, RCX, R8, R9 */
                    
                    for (int i = 0; i < 6; i++) {
                        if (strcmp(src_var, param_names[i]) == 0) {
                            src_reg_id = param_regs[i];
                            break;
                        }
                    }
                    
                    /* 如果找到了参数对应的寄存器，生成MOV r64, r64指令 */
                    if (src_reg_id >= 0 && src_reg_id != reg_id) {
                        /* MOV dst_reg, src_reg - 3 bytes */
                        unsigned char rex = 0x48;
                        if (src_reg_id > 7 || reg_id > 7) {
                            if (src_reg_id > 7) rex |= 0x01;  /* REX.B for source */
                            if (reg_id > 7) rex |= 0x04;       /* REX.R for dest */
                        }
                        unsigned char opcode = 0x89;  /* MOV r/m64, r64 */
                        unsigned char modrm = 0xC0 | ((src_reg_id & 0x7) << 3) | (reg_id & 0x7);
                        
                        code[0] = rex;
                        code[1] = opcode;
                        code[2] = modrm;
                        len = 3;
                        
                        if (emit_binary(gen, code, len) != 0) {
                            codegen_error(gen, "Failed to emit MOV %s, %s", reg_name, src_var);
                        }
                        break;
                    }
                }
            }
        }
        
        /* 普通赋值处理（汇编模式） */
        gen_expression(gen, right);
        emit(gen, "    pushq %%rax\n");  /* 保存右侧值 */
        
        /* 根据左侧类型生成存储代码 */
        if (left->type == AST_IDENT) {
            emit(gen, "    popq %%rax\n");
            emit(gen, "    # Store to variable: %s\n", left->data.ident.name);
        } else if (left->type == AST_UNARY_OP && strcmp(left->data.unary_op.op, "*") == 0) {
            emit(gen, "    popq %%rax\n");
            gen_expression(gen, left->data.unary_op.operand);
            emit(gen, "    popq %%rcx\n");
            emit(gen, "    movq %%rcx, (%%rax)\n");
        } else if (left->type == AST_ACCESS) {
            emit(gen, "    popq %%rax\n");
            emit(gen, "    # Store to member: %s\n", left->data.access.member);
        } else {
            emit(gen, "    popq %%rax\n");
            emit(gen, "    # Generic assignment\n");
        }
        break;
    }
        
    case AST_EXPR_STMT:
        gen_expression(gen, stmt->data.assignment.left);
        break;
        
    case AST_VAR_DECL:
        if (strcmp(stmt->data.var_decl.name, "__tuple_pattern__") == 0) {
            /* 元组解构赋值 */
            emit(gen, "    # Tuple destructuring\n");
            if (stmt->data.var_decl.init) {
                gen_expression(gen, stmt->data.var_decl.init);
                /* 在实际实现中，应该提取元组的各个元素并绑定到变量 */
            }
        } else {
            /* 普通变量声明 */
            /* 处理变量的类型，包括泛型类型参数 */
            if (stmt->data.var_decl.type && stmt->data.var_decl.type->type == AST_TYPE) {
                char *full_type = get_full_type_name(stmt->data.var_decl.type);
                emit(gen, "    # Variable: %s with type: %s\n",
                     stmt->data.var_decl.name, full_type);
                free(full_type);
            } else {
                emit(gen, "    # Variable: %s\n", stmt->data.var_decl.name);
            }
            
            if (stmt->data.var_decl.init) {
                gen_expression(gen, stmt->data.var_decl.init);
            }
        }
        break;
        
    case AST_BLOCK:
        for (int i = 0; i < stmt->data.block.stmt_count; i++) {
            gen_statement(gen, stmt->data.block.statements[i]);
        }
        break;
        
    case AST_IF_STMT: {
        int label_else = get_label(gen);
        int label_end = get_label(gen);
        
        gen_expression(gen, stmt->data.if_stmt.condition);
        emit(gen, "    testq %%rax, %%rax\n");
        emit(gen, "    jz .L%d\n", label_else);
        gen_statement(gen, stmt->data.if_stmt.then_branch);
        emit(gen, "    jmp .L%d\n", label_end);
        emit(gen, ".L%d:\n", label_else);
        if (stmt->data.if_stmt.else_branch) {
            gen_statement(gen, stmt->data.if_stmt.else_branch);
        }
        emit(gen, ".L%d:\n", label_end);
        break;
    }
        
    case AST_WHILE_STMT: {
        int label_loop = get_label(gen);
        int label_end = get_label(gen);
        
        emit(gen, ".L%d:\n", label_loop);
        gen_expression(gen, stmt->data.while_stmt.condition);
        emit(gen, "    testq %%rax, %%rax\n");
        emit(gen, "    jz .L%d\n", label_end);
        gen_statement(gen, stmt->data.while_stmt.body);
        emit(gen, "    jmp .L%d\n", label_loop);
        emit(gen, ".L%d:\n", label_end);
        break;
    }
    
    case AST_MATCH_STMT: {
        /* 简化版本：只生成 match 表达式的求值 */
        if (stmt->data.match_stmt.expr) {
            gen_expression(gen, stmt->data.match_stmt.expr);
        }
        emit(gen, "    # Match statement (simplified)\n");
        break;
    }
    
    case AST_SWITCH_STMT: {
        /* Switch 语句代码生成 */
        int label_default = -1;
        int label_end = get_label(gen);
        
        /* 生成 switch 表达式求值 */
        if (stmt->data.switch_stmt.expr) {
            gen_expression(gen, stmt->data.switch_stmt.expr);
            emit(gen, "    pushq %%rax\n");  /* 保存 switch 值 */
        }
        
        /* 为每个 case 生成跳转 */
        int *case_labels = (int*)malloc(sizeof(int) * stmt->data.switch_stmt.case_count);
        for (int i = 0; i < stmt->data.switch_stmt.case_count; i++) {
            case_labels[i] = get_label(gen);
        }
        
        if (stmt->data.switch_stmt.default_case) {
            label_default = get_label(gen);
        }
        
        /* 简化版本：生成 case 标签和代码 */
        for (int i = 0; i < stmt->data.switch_stmt.case_count; i++) {
            ASTNode *case_node = stmt->data.switch_stmt.cases[i];
            emit(gen, ".L%d:  # case %d\n", case_labels[i], i);
            
            /* 生成 case 体中的语句 */
            for (int j = 0; j < case_node->data.switch_case.stmt_count; j++) {
                gen_statement(gen, case_node->data.switch_case.statements[j]);
            }
            emit(gen, "    jmp .L%d\n", label_end);
        }
        
        /* 生成 default 代码 */
        if (stmt->data.switch_stmt.default_case) {
            emit(gen, ".L%d:  # default\n", label_default);
            ASTNode *def_case = stmt->data.switch_stmt.default_case;
            for (int j = 0; j < def_case->data.switch_case.stmt_count; j++) {
                gen_statement(gen, def_case->data.switch_case.statements[j]);
            }
        }
        
        emit(gen, ".L%d:  # end switch\n", label_end);
        emit(gen, "    popq %%rax\n");  /* 恢复栈 */
        free(case_labels);
        break;
    }
    
    case AST_GUARD_STMT: {
        /* Guard 语句代码生成
         * guard let binding = expr else { ... }
         * 简化版本：求值表达式，如果为假则跳转到 else 分支 */
        
        int label_else = get_label(gen);
        int label_end = get_label(gen);
        
        if (stmt->data.guard_stmt.binding_expr) {
            /* guard let 形式 */
            gen_expression(gen, stmt->data.guard_stmt.binding_expr);
            emit(gen, "    testq %%rax, %%rax\n");
            emit(gen, "    jz .L%d\n", label_else);
        } else if (stmt->data.guard_stmt.condition) {
            /* guard condition 形式 */
            gen_expression(gen, stmt->data.guard_stmt.condition);
            emit(gen, "    testq %%rax, %%rax\n");
            emit(gen, "    jz .L%d\n", label_else);
        }
        
        /* 如果满足条件，继续执行（什么都不做，直接跳到 end） */
        emit(gen, "    jmp .L%d\n", label_end);
        
        /* else 分支 */
        emit(gen, ".L%d:\n", label_else);
        if (stmt->data.guard_stmt.else_branch) {
            gen_statement(gen, stmt->data.guard_stmt.else_branch);
        }
        
        emit(gen, ".L%d:\n", label_end);
        break;
    }
    
    case AST_DEFER_STMT: {
        /* Defer 语句 - 记录需要在作用域退出时执行的代码
         * 简化版本：直接执行（真正的 defer 需要运行时支持堆栈） */
        emit(gen, "    # Defer statement (runtime stack required)\n");
        gen_statement(gen, stmt->data.defer_stmt.body);
        break;
    }
    
    case AST_METAL_BLOCK:
        gen_metal_block(gen, stmt);
        break;
    
    case AST_ASM_BLOCK:
        gen_asm_block(gen, stmt);
        break;
    
    case AST_BYTES_BLOCK:
        gen_bytes_block(gen, stmt);
        break;
    
    case AST_IMPORT_STMT:
        gen_import_stmt(gen, stmt);
        break;
    
    case AST_STRUCT_DECL:
        gen_struct_decl(gen, stmt);
        break;
    
    /* 硅基语义节点 - 工业级实现 */
    case AST_SILICON_BLOCK:
        /* 硅基语义块的处理 */
        silicon_codegen_silicon_block(gen->output, stmt);
        break;
    
    case AST_MICROARCH_CONFIG:
        /* 微架构配置 */
        silicon_codegen_microarch_config(gen->output, stmt);
        break;
    
    case AST_PIPELINE_BLOCK:
        /* 流水线块 */
        silicon_codegen_pipeline_block(gen->output, stmt);
        break;
    
    case AST_PIPELINE_BARRIER:
        /* 管线屏障 */
        silicon_codegen_pipeline_barrier(gen->output, stmt);
        break;
    
    case AST_PIPELINE_HINT:
        /* 管线提示 */
        silicon_codegen_pipeline_hint(gen->output, stmt);
        break;
    
    case AST_CACHE_OPERATION:
        /* 缓存操作 */
        silicon_codegen_cache_operation(gen->output, stmt);
        break;
    
    case AST_PREFETCH_OPERATION:
        /* 预取操作 */
        silicon_codegen_prefetch_operation(gen->output, stmt);
        break;
    
    case AST_SYNTAX_OPCODE_DEF:
        /* 操作码定义 */
        silicon_codegen_syntax_opcode(gen->output, stmt);
        break;
    
    case AST_PHYS_TYPE:
        /* 物理硬连线类型 */
        silicon_codegen_phys_type(gen->output, stmt);
        break;
    
    /* ==================== 硬件层节点代码生成 ==================== */
    
    case AST_HW_BLOCK: {
        /* hardware { ... } 硬件层块 - 工业级直接二进制生成 */
        int saved_hardware_flag = gen->in_hardware_block;
        gen->in_hardware_block = 1;
        
        if (stmt->data.hw_block.stmt_count > 0) {
            for (int i = 0; i < stmt->data.hw_block.stmt_count; i++) {
                gen_statement(gen, stmt->data.hw_block.statements[i]);
            }
        }
        
        gen->in_hardware_block = saved_hardware_flag;
        break;
    }
    
    case AST_HW_ISA_CALL: {
        /** hardware\isa\*() ISA 直通调用 - 工业级实现
         *
         * 支持x86-64和ARM64两种架构
         *
         * x86-64模式：
         * 前端已经预计算了完整的操作码字节，包括：
         * - REX 前缀（如果需要）
         * - 操作码字节
         * - ModRM/SIB 字节
         * - 立即数
         * - 位移
         *
         * ARM64模式：
         * 根据ISA操作名称和参数动态生成ARM64指令编码
         */
        if (!gen->in_hardware_block) {
            codegen_error(gen, "ISA calls only allowed in hardware blocks");
            break;
        }

        const char *isa_op = stmt->data.hw_isa_call.isa_operation;

        /* ===== ARM64指令生成路径 ===== */
        /* 检测硬件语义操作并映射到ARM64指令 */
        if (isa_op && (strstr(isa_op, "mfence") || strstr(isa_op, "clflush") ||
                       strstr(isa_op, "tlbflush") || strstr(isa_op, "barrier") ||
                       strstr(isa_op, "syscall"))) {
            
            uint8_t a64_code[16];
            int a64_len = 0;

            /* xia.txt硬件语义映射：
             * - mfence() => ARM64: DSB SY
             * - clflush() => ARM64: DC CIVAC
             * - tlbflush() => ARM64: TLBI VMALLE1IS
             * - barrier/fence => ARM64: DMB/DSB
             */
            
            if (strstr(isa_op, "mfence") != NULL) {
                a64_len = a64_hw_generate_isa_opcode("mfence", a64_code);
            } else if (strstr(isa_op, "clflush") != NULL) {
                a64_len = a64_hw_generate_isa_opcode("clflush", a64_code);
            } else if (strstr(isa_op, "tlbflush") != NULL) {
                a64_len = a64_hw_generate_isa_opcode("tlbflush", a64_code);
            } else if (strstr(isa_op, "dsb") != NULL) {
                a64_len = a64_hw_generate_isa_opcode("dsb", a64_code);
            } else if (strstr(isa_op, "dmb") != NULL) {
                a64_len = a64_hw_generate_isa_opcode("dmb", a64_code);
            } else if (strstr(isa_op, "isb") != NULL) {
                a64_len = a64_hw_generate_isa_opcode("isb", a64_code);
            } else if (strstr(isa_op, "syscall") != NULL) {
                /* syscall等异常操作也可以映射到ARM64等价指令 */
                a64_len = a64_hw_generate_isa_opcode("bl", a64_code);
            }

            if (a64_len > 0 && a64_len <= 16) {
                if (emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 ISA call: %s", isa_op);
                }
            } else if (a64_len < 0) {
                codegen_error(gen, "Unknown ARM64 ISA operation: %s", isa_op);
            }
        }
        /* ===== x86-64操作码预计算路径 ===== */
        else if (stmt->data.hw_isa_call.opcode_length > 0 &&
                 stmt->data.hw_isa_call.opcode_length <= 16) {
            
            if (emit_binary(gen, stmt->data.hw_isa_call.opcode_bytes,
                           stmt->data.hw_isa_call.opcode_length) != 0) {
                codegen_error(gen, "Failed to emit ISA call machine code: %s",
                             isa_op ? isa_op : "unknown");
            }
        } else {
            /* 如果没有预计算的操作码且不是已识别的ARM64操作 */
            codegen_error(gen, "Invalid ISA call: missing or invalid opcode bytes for %s",
                         isa_op ? isa_op : "unknown");
        }
        break;
    }
    
    case AST_HW_REG_BINDING: {
        /* var x: reg<"rax", UInt64> 物理寄存器绑定 */
        const char *reg_name = stmt->data.hw_reg_binding.reg_name;
        const char *binding_name = stmt->data.hw_reg_binding.binding_name;
        emit(gen, "    # Physical register binding: %s -> %s\n", binding_name, reg_name);
        break;
    }
    
    case AST_HW_VOLATILE_VIEW: {
        /* @volatile view<T> 挥发性视图 - 零拷贝视图
         *
         * x86-64模式：将基址存储到RAX，后续间接寻址直接访问
         * ARM64模式：将基址存储到X0，后续使用ARM64寻址模式访问
         *
         * 关键特性：零拷贝（no-copy）- 不搬运任何数据，仅使用内存指针
         *
         * 示例：
         *   @volatile view<PacketHeader> pkt = base_ptr
         *   pkt.length => 直接从内存地址读取 (不拷贝整个结构体)
         */
        
        if (stmt->data.hw_volatile_view.base_address) {
            gen_expression(gen, stmt->data.hw_volatile_view.base_address);
        }
        
        /* ARM64: 基址已经在X0中，后续访问使用基址+偏移的寻址模式
         * 例如：LDR X1, [X0, #8]  // 读取偏移8字节处的值
         * 不需要任何中间拷贝，内存地址直接用于寻址
         */
        
        /* element_type contains the view<T> type declaration node */
        if (stmt->data.hw_volatile_view.element_type) {
            emit(gen, "    # Volatile view<T> (zero-copy, base address in register)\n");
            /* The base_address contains the memory pointer expression */
            if (stmt->data.hw_volatile_view.base_address) {
                emit(gen, "    # Base address computed from expression\n");
            }
        } else {
            emit(gen, "    # Volatile view<T> (zero-copy, base in register)\n");
        }
        break;
    }
    
    case AST_HW_GATE_FUNC: {
        /* @gate(type: \interrupt) 门函数 */
        const char *gate_type = stmt->data.hw_gate_func.gate_type_name;
        emit(gen, "    # Gate function: %s\n", gate_type);
        
        if (stmt->data.hw_gate_func.body) {
            gen_statement(gen, stmt->data.hw_gate_func.body);
        }
        break;
    }
    
    case AST_HW_MORPH_BLOCK: {
        /* morph { ... } 形态置换块 */
        emit(gen, "    # Morph block (context switching)\n");
        if (stmt->data.hw_morph_block.stmt_count > 0) {
            for (int i = 0; i < stmt->data.hw_morph_block.stmt_count; i++) {
                gen_statement(gen, stmt->data.hw_morph_block.statements[i]);
            }
        }
        break;
    }
    
    case AST_HW_VECTOR_TYPE: {
        /* vector<T, N> 向量类型 */
        emit(gen, "    # Vector type: size=%d, unit=%s\n",
             stmt->data.hw_vector_type.vector_size,
             stmt->data.hw_vector_type.vector_unit);
        break;
    }
    
    case AST_HW_CONTROL_REG: {
        /* CPU/Current\Control\CR0 控制寄存器访问 - 支持x86-64和ARM64
         *
         * x86-64映射：
         *   CR0, CR2, CR3, CR4, CR8 => MOV CRx, RAX / MOV RAX, CRx
         *
         * ARM64映射（xia.txt硬件语义）：
         *   CR0 => SCTLR_EL1   (System Control Register)
         *   CR3 => TTBR0_EL1   (Translation Table Base Register 0)
         *   CR4 => TCR_EL1     (Translation Control Register)
         *   => MRS X0, sysreg / MSR sysreg, X0
         */
        
        const char *reg_name = stmt->data.hw_control_reg.reg_name;
        uint8_t a64_code[4];
        int a64_len = 0;
        
        if (stmt->data.hw_control_reg.value) {
            /* 写操作：评估右侧值（在RAX/X0中）后写入寄存器 */
            gen_expression(gen, stmt->data.hw_control_reg.value);
            
            /* ===== ARM64寄存器写路径 ===== */
            if (reg_name && strstr(reg_name, "TTBR") != NULL) {
                /* TTBR0_EL1写操作 => MSR TTBR0_EL1, X0 */
                a64_len = a64_hw_generate_system_register_access("TTBR0_EL1", 1, 0, a64_code);
                if (a64_len > 0 && emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 TTBR0_EL1 write");
                }
            } else if (reg_name && strstr(reg_name, "SCTLR") != NULL) {
                /* SCTLR_EL1写操作 => MSR SCTLR_EL1, X0 */
                a64_len = a64_hw_generate_system_register_access("SCTLR_EL1", 1, 0, a64_code);
                if (a64_len > 0 && emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 SCTLR_EL1 write");
                }
            }
            /* ===== x86-64控制寄存器写路径 ===== */
            else if (reg_name && strncmp(reg_name, "CR", 2) == 0) {
                char cr_num = reg_name[2];  /* '0', '2', '3', '4', '8' */
                if (cr_num == '0' || cr_num == '2' || cr_num == '3' ||
                    cr_num == '4' || cr_num == '8') {
                    emit(gen, "    mov %%rax, %%cr%c\n", cr_num);
                }
            }
        } else {
            /* 读操作：从寄存器读取值到RAX/X0中 */
            
            /* ===== ARM64寄存器读路径 ===== */
            if (reg_name && strstr(reg_name, "TTBR") != NULL) {
                /* TTBR0_EL1读操作 => MRS X0, TTBR0_EL1 */
                a64_len = a64_hw_generate_system_register_access("TTBR0_EL1", 0, 0, a64_code);
                if (a64_len > 0 && emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 TTBR0_EL1 read");
                }
            } else if (reg_name && strstr(reg_name, "SCTLR") != NULL) {
                /* SCTLR_EL1读操作 => MRS X0, SCTLR_EL1 */
                a64_len = a64_hw_generate_system_register_access("SCTLR_EL1", 0, 0, a64_code);
                if (a64_len > 0 && emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 SCTLR_EL1 read");
                }
            }
            /* ===== x86-64控制寄存器读路径 ===== */
            else if (reg_name && strncmp(reg_name, "CR", 2) == 0) {
                char cr_num = reg_name[2];
                if (cr_num == '0' || cr_num == '2' || cr_num == '3' ||
                    cr_num == '4' || cr_num == '8') {
                    emit(gen, "    mov %%cr%c, %%rax\n", cr_num);
                }
            }
        }
        break;
    }
    
    case AST_HW_FLAG_ACCESS: {
        /* CPU/Flags\Carry 标志位访问 - 支持x86-64和ARM64
         *
         * x86-64映射：
         *   Carry/Enable => CLC / STC
         *   Interrupt/Enable => CLI / STI
         *   Zero/Enable => 使用 POPFQ/PUSHFQ 操作
         *
         * ARM64映射（xia.txt）：
         *   Interrupt/Enable => 中断使能位 (通过ICC_PMR_EL1或类似)
         *   通常通过系统寄存器操作：MSR/MRS
         */
        
        const char *flag_name = stmt->data.hw_flag_access.flag_name;
        uint8_t a64_code[4];
        int a64_len = 0;
        
        if (strcmp(flag_name, "Interrupt/Enable") == 0 || strcmp(flag_name, "IF") == 0) {
            /* 中断使能标志处理 */
            if (stmt->data.hw_flag_access.value) {
                /* ===== ARM64: 使能中断 ===== */
                /* DAIF寄存器位[7]=IF标志，0=中断使能 */
                a64_len = a64_hw_generate_isa_opcode("isb", a64_code);
                if (a64_len > 0 && emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 interrupt enable");
                }
                /* ===== x86-64: 使能中断 ===== */
                emit(gen, "    sti                # Enable interrupts (x86-64)\n");
            } else {
                /* ===== ARM64: 禁用中断 ===== */
                /* 在ARM64上通过清除DAIF.I位禁用中断 */
                a64_len = a64_hw_generate_isa_opcode("isb", a64_code);
                if (a64_len > 0 && emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 interrupt disable");
                }
                /* ===== x86-64: 禁用中断 ===== */
                emit(gen, "    cli                # Disable interrupts (x86-64)\n");
            }
        } else if (strstr(flag_name, "Carry") || strstr(flag_name, "CF")) {
            /* 进位标志处理 */
            if (stmt->data.hw_flag_access.value) {
                emit(gen, "    stc                # Set Carry Flag (x86-64)\n");
                /* ARM64无直接等价物，通过NZCV寄存器的C位 */
            } else {
                emit(gen, "    clc                # Clear Carry Flag (x86-64)\n");
            }
        } else {
            /* 通用标志位处理 */
            if (stmt->data.hw_flag_access.value) {
                gen_expression(gen, stmt->data.hw_flag_access.value);
                emit(gen, "    push %%rax         # Save flag value\n");
                emit(gen, "    popfq              # Load into RFLAGS (x86-64)\n");
                /* ARM64: 需要先将值写入NZCV寄存器 */
                a64_len = a64_hw_generate_isa_opcode("msr", a64_code);
                if (a64_len > 0 && emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 flag write");
                }
            } else {
                /* 读取标志位 */
                emit(gen, "    pushfq             # Save RFLAGS (x86-64)\n");
                emit(gen, "    pop %%rax          # Load into RAX\n");
                /* ARM64: 从NZCV寄存器读取 */
                a64_len = a64_hw_generate_isa_opcode("mrs", a64_code);
                if (a64_len > 0 && emit_binary(gen, a64_code, a64_len) != 0) {
                    codegen_error(gen, "Failed to emit ARM64 flag read");
                }
            }
        }
        break;
    }
        
    default:
        break;
    }
}

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
} McBuf;

typedef struct {
    char *name;
    uint64_t offset;
    uint64_t size;
} McFuncSymbol;

typedef struct {
    char *target_name;
    size_t rel_off;
    int rel_width;
} McCallFixup;

typedef struct {
    int bound;
    size_t pos;
} McLabel;

typedef struct {
    size_t rel_off;
    int rel_width;
    int label_id;
} McBranchFixup;

/* One function's ABI-facing scalar signature.  Only the type *names* matter
 * here; layout and argument registers stay with the existing emitters. */
typedef struct McFuncSig {
    const char *name;
    const char *return_type;
    const char **param_types;
    int param_count;
} McFuncSig;

typedef enum {
    MC_SYM_PARAM = 0,
    MC_SYM_STACK = 1,
    MC_SYM_REG_ALIAS = 2,
    MC_SYM_CONST = 3,
    MC_SYM_VEC_ALIAS = 4,
    MC_SYM_GLOBAL = 5,
    MC_SYM_PULSE_MEM = 6
} McSymbolKind;

typedef struct {
    char *name;
    McSymbolKind kind;
    int param_index;
    int32_t stack_offset; /* rbp-relative negative offset */
    int reg_id;
    int vec_reg_id;
    uint64_t const_value;
    char *type_name;
} McSymbol;

typedef struct {
    char *name;
    uint32_t offset;
    uint32_t size;
    uint32_t elem_size;
    char *type_name;
} McStructField;

typedef struct {
    char *name;
    McStructField *fields;
    size_t field_count;
    size_t field_cap;
    uint32_t byte_size;
} McStructInfo;

/* ---------------- 替换开始：找到这些旧结构体并覆盖 ---------------- */
typedef struct {
    size_t code_off;
    size_t truth_off;
    uint8_t form;   /* 0 = ADR, 1 = ADRP+ADD (AArch64 far address) */
} McTruthFixup;

/* 函数地址前向引用修正（&func / func 作为立即地址） */
typedef struct {
    char *target_name;
    size_t disp_off;
} McFuncAddrFixup;

/* -------------------------------------------------------------------------
 * Hosted-runtime bookkeeping (macOS dynamic Mach-O today; aecb later).
 *
 * Codegen is the only layer that knows where ActFlow references a truth or
 * pulse cell, and where a call to an external symbol is.  A hosted weaver
 * needs those byte offsets *after* it has chosen final zone addresses.  The
 * records below are the contract between the two halves.  They are copied out
 * of McCtx before it is freed; the strings are owned by CodegenRuntime.
 * ------------------------------------------------------------------------- */
typedef struct {
    char *name;      /* Aethelium declaration name */
    char *symbol;    /* C symbol without ABI prefix */
    char *dylib;     /* logical library name, usually "System" */
    int mode;        /* 1 dynamic, 2 static */
    int platform;    /* 1 Darwin, 2 Windows, 0 any */
} McExternDecl;

typedef struct {
    uint32_t code_offset;
    uint32_t rel_width;
    uint32_t library_index;
    uint64_t symbol_offset;
} McStaticCall;

typedef struct {
    uint64_t code_off;
    uint64_t target_off;  /* truth/pulse buffer offset */
    int is_pulse;
    uint8_t form;         /* 0 = ADR, 1 = ADRP+ADD */
} McZoneFixup;

struct CodegenRuntime {
    const AetheliumAbiProfile *abi;

    McExternDecl *externs;
    size_t extern_count;
    size_t extern_cap;

    CodegenExternalCall *calls;
    size_t call_count;
    size_t call_cap;

    McZoneFixup *zone_fixups;
    size_t zone_fixup_count;
    size_t zone_fixup_cap;

    uint64_t code_size;
    uint64_t mirror_size;
    uint64_t truth_size;
    uint64_t pulse_size;
    uint64_t user_entry_offset;
    uint64_t runtime_entry_offset;
    int has_runtime_entry;

    CodegenSymbol *symbols;
    size_t symbol_count;
    size_t symbol_cap;
    CodegenImport *imports;
    size_t import_count;
    size_t import_cap;

    CodegenHostLibrary *libraries;
    size_t library_count;
    size_t library_cap;

    CodegenPeImportCall *pe_imports;
    size_t pe_import_count;
    size_t pe_import_cap;

    McStaticCall *static_calls;
    size_t static_call_count;
    size_t static_call_cap;
};

static void codegen_runtime_free(CodegenRuntime *rt) {
    size_t i;
    if (!rt) return;
    for (i = 0; i < rt->extern_count; i++) {
        free(rt->externs[i].name);
        free(rt->externs[i].symbol);
        free(rt->externs[i].dylib);
    }
    free(rt->externs);
    for (i = 0; i < rt->call_count; i++) {
        free((void *)rt->calls[i].symbol);
        free((void *)rt->calls[i].dylib);
    }
    free(rt->calls);
    free(rt->zone_fixups);
    for (i = 0; i < rt->symbol_count; i++) free((void *)rt->symbols[i].name);
    free(rt->symbols);
    for (i = 0; i < rt->import_count; i++) {
        free((void *)rt->imports[i].symbol);
        free((void *)rt->imports[i].dylib);
    }
    free(rt->imports);
    for (i = 0; i < rt->library_count; i++) {
        size_t j;
        free((void *)rt->libraries[i].logical);
        free((void *)rt->libraries[i].path);
        free((void *)rt->libraries[i].dll_name);
        free(rt->libraries[i].blob);
        for (j = 0; j < rt->libraries[i].export_count; j++) {
            free((void *)rt->libraries[i].exports[j].library);
            free((void *)rt->libraries[i].exports[j].name);
            free((void *)rt->libraries[i].exports[j].symbol);
        }
        free(rt->libraries[i].exports);
    }
    free(rt->libraries);
    for (i = 0; i < rt->pe_import_count; i++) {
        free((void *)rt->pe_imports[i].dll);
        free((void *)rt->pe_imports[i].symbol);
    }
    free(rt->pe_imports);
    free(rt->static_calls);
    free(rt);
}

static CodegenRuntime *codegen_runtime_create(void) {
    CodegenRuntime *rt = (CodegenRuntime *)calloc(1, sizeof(CodegenRuntime));
    return rt;
}

static int codegen_runtime_add_symbol(CodegenRuntime *rt, const char *name,
                                      uint64_t offset, uint64_t size,
                                      uint32_t kind, uint32_t section) {
    CodegenSymbol *sym;
    if (!rt || !name) return -1;
    if (rt->symbol_count >= rt->symbol_cap) {
        size_t cap = rt->symbol_cap ? rt->symbol_cap * 2 : 32;
        CodegenSymbol *ns = (CodegenSymbol *)realloc(rt->symbols, cap * sizeof(*ns));
        if (!ns) return -1;
        rt->symbols = ns;
        rt->symbol_cap = cap;
    }
    sym = &rt->symbols[rt->symbol_count++];
    memset(sym, 0, sizeof(*sym));
    sym->name = strdup(name);
    sym->offset = offset;
    sym->size = size;
    sym->kind = kind;
    sym->section = section;
    return sym->name ? 0 : -1;
}

static int codegen_runtime_add_import(CodegenRuntime *rt, const char *symbol,
                                      const char *dylib) {
    CodegenImport *imp;
    size_t i;
    if (!rt || !symbol) return -1;
    for (i = 0; i < rt->import_count; i++) {
        if (strcmp(rt->imports[i].symbol, symbol) == 0 &&
            strcmp(rt->imports[i].dylib, dylib ? dylib : "System") == 0)
            return 0;
    }
    if (rt->import_count >= rt->import_cap) {
        size_t cap = rt->import_cap ? rt->import_cap * 2 : 16;
        CodegenImport *ni = (CodegenImport *)realloc(rt->imports, cap * sizeof(*ni));
        if (!ni) return -1;
        rt->imports = ni;
        rt->import_cap = cap;
    }
    imp = &rt->imports[rt->import_count];
    memset(imp, 0, sizeof(*imp));
    imp->symbol = strdup(symbol);
    imp->dylib = strdup(dylib ? dylib : "System");
    imp->index = (uint32_t)rt->import_count;
    if (!imp->symbol || !imp->dylib) return -1;
    rt->import_count++;
    return 0;
}


static CodegenHostLibrary *codegen_runtime_find_library(CodegenRuntime *rt,
                                                        const char *name) {
    size_t i;
    if (!rt || !name) return NULL;
    for (i = 0; i < rt->library_count; i++) {
        if (rt->libraries[i].logical &&
            strcasecmp(rt->libraries[i].logical, name) == 0) {
            return &rt->libraries[i];
        }
    }
    return NULL;
}

static CodegenHostExport *codegen_library_find_export(CodegenHostLibrary *lib,
                                                      const char *name) {
    size_t i;
    char prefixed[512];
    const char *alt = NULL;
    if (!lib || !name) return NULL;
    if (name[0] == '_') {
        alt = name + 1;
    } else if (strlen(name) + 1 < sizeof(prefixed)) {
        prefixed[0] = '_';
        strcpy(prefixed + 1, name);
        alt = prefixed;
    }
    for (i = 0; i < lib->export_count; i++) {
        if (lib->exports[i].name && strcasecmp(lib->exports[i].name, name) == 0) return &lib->exports[i];
        if (lib->exports[i].symbol && strcmp(lib->exports[i].symbol, name) == 0) return &lib->exports[i];
        if (alt && lib->exports[i].name && strcasecmp(lib->exports[i].name, alt) == 0) return &lib->exports[i];
        if (alt && lib->exports[i].symbol && strcmp(lib->exports[i].symbol, alt) == 0) return &lib->exports[i];
    }
    return NULL;
}

static int codegen_runtime_add_pe_import(CodegenRuntime *rt, uint32_t code_off,
                                         const char *dll, const char *symbol) {
    CodegenPeImportCall *grown;
    CodegenPeImportCall *c;
    size_t i;
    if (!rt || !dll || !symbol) return -1;
    for (i = 0; i < rt->pe_import_count; i++) {
        if (rt->pe_imports[i].code_offset == code_off) return 0;
    }
    if (rt->pe_import_count >= rt->pe_import_cap) {
        size_t cap = rt->pe_import_cap ? rt->pe_import_cap * 2 : 16;
        grown = (CodegenPeImportCall *)realloc(rt->pe_imports, cap * sizeof(*grown));
        if (!grown) return -1;
        rt->pe_imports = grown;
        rt->pe_import_cap = cap;
    }
    c = &rt->pe_imports[rt->pe_import_count++];
    c->code_offset = code_off;
    c->dll = strdup(dll);
    c->symbol = strdup(symbol);
    if (!c->dll || !c->symbol) return -1;
    return 0;
}

static int codegen_runtime_add_static_call(CodegenRuntime *rt, uint32_t code_off,
                                           uint32_t rel_width, uint32_t library_index,
                                           uint64_t symbol_offset) {
    McStaticCall *grown;
    McStaticCall *c;
    if (!rt) return -1;
    if (rt->static_call_count >= rt->static_call_cap) {
        size_t cap = rt->static_call_cap ? rt->static_call_cap * 2 : 16;
        grown = (McStaticCall *)realloc(rt->static_calls, cap * sizeof(*grown));
        if (!grown) return -1;
        rt->static_calls = grown;
        rt->static_call_cap = cap;
    }
    c = &rt->static_calls[rt->static_call_count++];
    c->code_offset = code_off;
    c->rel_width = rel_width;
    c->library_index = library_index;
    c->symbol_offset = symbol_offset;
    return 0;
}

int codegen_register_host_library(CodeGenerator *gen, const char *logical,
                                  const char *path, int kind, int platform,
                                  const char *dll_name) {
    CodegenRuntime *rt;
    CodegenHostLibrary *lib;
    if (!gen || !gen->runtime || !logical || !path) return -1;
    rt = gen->runtime;
    if (codegen_runtime_find_library(rt, logical)) return 0;
    if (rt->library_count >= rt->library_cap) {
        size_t cap = rt->library_cap ? rt->library_cap * 2 : 8;
        CodegenHostLibrary *nl = (CodegenHostLibrary *)realloc(rt->libraries, cap * sizeof(*nl));
        if (!nl) return -1;
        rt->libraries = nl;
        rt->library_cap = cap;
    }
    lib = &rt->libraries[rt->library_count];
    memset(lib, 0, sizeof(*lib));
    lib->logical = strdup(logical);
    lib->path = strdup(path);
    lib->dll_name = strdup(dll_name ? dll_name : path);
    lib->kind = kind;
    lib->platform = platform;
    if (!lib->logical || !lib->path || !lib->dll_name) return -1;
    rt->library_count++;
    return 0;
}

int codegen_register_host_export(CodeGenerator *gen, const char *library,
                                 const char *name, const char *symbol,
                                 uint64_t offset, int has_offset) {
    CodegenRuntime *rt;
    CodegenHostLibrary *lib;
    CodegenHostExport *ex;
    if (!gen || !gen->runtime || !library || !name) return -1;
    rt = gen->runtime;
    lib = codegen_runtime_find_library(rt, library);
    if (!lib) return -1;
    if (lib->export_count >= lib->export_capacity) {
        size_t cap = lib->export_capacity ? lib->export_capacity * 2 : 8;
        CodegenHostExport *ne = (CodegenHostExport *)realloc(lib->exports, cap * sizeof(*ne));
        if (!ne) return -1;
        lib->exports = ne;
        lib->export_capacity = cap;
    }
    ex = &lib->exports[lib->export_count];
    memset(ex, 0, sizeof(*ex));
    ex->library = strdup(library);
    ex->name = strdup(name);
    ex->symbol = symbol ? strdup(symbol) : NULL;
    ex->offset = offset;
    ex->has_offset = has_offset;
    lib->export_count++;
    return 0;
}

int codegen_register_static_blob(CodeGenerator *gen, const char *library,
                                 const uint8_t *data, size_t size) {
    CodegenRuntime *rt;
    CodegenHostLibrary *lib;
    if (!gen || !gen->runtime || !library || !data) return -1;
    rt = gen->runtime;
    lib = codegen_runtime_find_library(rt, library);
    if (!lib) return -1;
    free(lib->blob);
    lib->blob = (uint8_t *)malloc(size ? size : 1);
    if (!lib->blob) return -1;
    if (size) memcpy(lib->blob, data, size);
    lib->blob_size = size;
    return 0;
}


static void mc_write_u32le_at(uint8_t *data, size_t size, size_t off, uint32_t v) {
    if (!data || off + 4 > size) return;
    data[off + 0] = (uint8_t)(v & 0xFF);
    data[off + 1] = (uint8_t)((v >> 8) & 0xFF);
    data[off + 2] = (uint8_t)((v >> 16) & 0xFF);
    data[off + 3] = (uint8_t)((v >> 24) & 0xFF);
}

int codegen_blend_static_blobs(CodeGenerator *gen, const uint8_t *code, size_t code_size,
                               uint8_t **out_data, size_t *out_size,
                               char *err, size_t err_size) {
    CodegenRuntime *rt;
    size_t *offsets = NULL;
    size_t total, i;
    uint8_t *out = NULL;
    if (err && err_size) err[0] = '\0';
    if (!gen || !gen->runtime || !code || !out_data || !out_size) return -1;
    rt = gen->runtime;
    {
        size_t si;
        int has_static = 0;
        for (si = 0; si < rt->library_count; si++) {
            if (rt->libraries[si].kind == 2) { has_static = 1; break; }
        }
        if (!has_static) {
            *out_data = NULL;
            *out_size = 0;
            return 0;
        }
    }
    offsets = (size_t *)calloc(rt->library_count, sizeof(size_t));
    if (!offsets) return -1;
    total = code_size;
    for (i = 0; i < rt->library_count; i++) {
        CodegenHostLibrary *lib = &rt->libraries[i];
        if (lib->kind != 2) continue;
        if (!lib->blob || lib->blob_size == 0) {
            if (err) snprintf(err, err_size, "static library '%s' has no blob bytes",
                              lib->logical ? lib->logical : "?");
            free(offsets);
            return -1;
        }
        total = (total + 15u) & ~(size_t)15u;
        offsets[i] = total;
        total += lib->blob_size;
    }
    if (total > 64u * 1024u * 1024u) {
        if (err) snprintf(err, err_size, "static blobs exceed the 64 MiB image limit");
        free(offsets);
        return -1;
    }
    out = (uint8_t *)calloc(1, total ? total : 1);
    if (!out) { free(offsets); return -1; }
    memcpy(out, code, code_size);
    for (i = 0; i < rt->library_count; i++) {
        CodegenHostLibrary *lib = &rt->libraries[i];
        if (lib->kind != 2 || !lib->blob) continue;
        memcpy(out + offsets[i], lib->blob, lib->blob_size);
    }
    for (i = 0; i < rt->static_call_count; i++) {
        McStaticCall *c = &rt->static_calls[i];
        CodegenHostLibrary *lib;
        int64_t target;
        if (c->library_index >= rt->library_count) {
            if (err) snprintf(err, err_size, "static call references an unknown library");
            free(offsets); free(out); return -1;
        }
        lib = &rt->libraries[c->library_index];
        if (lib->kind != 2 || !lib->blob) {
            if (err) snprintf(err, err_size, "static call references '%s', which is not a static blob",
                              lib->logical ? lib->logical : "?");
            free(offsets); free(out); return -1;
        }
        target = (int64_t)offsets[c->library_index] + (int64_t)c->symbol_offset;
        if ((size_t)c->code_offset + 4 > total) {
            if (err) snprintf(err, err_size, "static call site is outside ActFlow");
            free(offsets); free(out); return -1;
        }
        if (c->rel_width == 26) {
            int64_t disp = target - (int64_t)c->code_offset;
            int64_t imm;
            if (disp & 3) {
                if (err) snprintf(err, err_size, "static call to unaligned AArch64 address");
                free(offsets); free(out); return -1;
            }
            imm = disp >> 2;
            if (imm < -(1 << 25) || imm >= (1 << 25)) {
                if (err) snprintf(err, err_size, "static call is out of AArch64 BL range");
                free(offsets); free(out); return -1;
            }
            mc_write_u32le_at(out, total, c->code_offset,
                              (uint32_t)(0x94000000u | ((uint32_t)imm & 0x03FFFFFFu)));
        } else if (c->rel_width == 4) {
            int64_t disp = target - (int64_t)(c->code_offset + 4);
            if (disp < INT32_MIN || disp > INT32_MAX) {
                if (err) snprintf(err, err_size, "static call is out of x86-64 rel32 range");
                free(offsets); free(out); return -1;
            }
            mc_write_u32le_at(out, total, c->code_offset, (uint32_t)(int32_t)disp);
        } else {
            if (err) snprintf(err, err_size, "unsupported static call width %u", c->rel_width);
            free(offsets); free(out); return -1;
        }
    }
    free(offsets);
    *out_data = out;
    *out_size = total;
    return 0;
}

const CodegenHostLibrary *codegen_host_libraries(CodeGenerator *gen, size_t *count) {
    if (count) *count = 0;
    if (!gen || !gen->runtime) return NULL;
    if (count) *count = gen->runtime->library_count;
    return gen->runtime->libraries;
}

int codegen_has_static_libraries(CodeGenerator *gen) {
    size_t i;
    if (!gen || !gen->runtime) return 0;
    for (i = 0; i < gen->runtime->library_count; i++) {
        if (gen->runtime->libraries[i].kind == 2) return 1;
    }
    return 0;
}

const CodegenPeImportCall *codegen_pe_import_calls(CodeGenerator *gen, size_t *count) {
    if (count) *count = 0;
    if (!gen || !gen->runtime) return NULL;
    if (count) *count = gen->runtime->pe_import_count;
    return gen->runtime->pe_imports;
}

static McExternDecl *codegen_runtime_find_extern(CodegenRuntime *rt, const char *name) {
    size_t i;
    if (!rt || !name) return NULL;
    for (i = 0; i < rt->extern_count; i++) {
        if (rt->externs[i].name && strcmp(rt->externs[i].name, name) == 0) {
            return &rt->externs[i];
        }
    }
    return NULL;
}

static int codegen_runtime_add_extern(CodegenRuntime *rt, const char *name,
                                      const char *symbol, const char *dylib,
                                      int mode, int platform) {
    McExternDecl *grown;
    McExternDecl *e;
    if (!rt || !name || !symbol || !dylib) return -1;
    if (codegen_runtime_find_extern(rt, name)) return 0;
    if (rt->extern_count >= rt->extern_cap) {
        size_t cap = rt->extern_cap ? rt->extern_cap * 2 : 16;
        grown = (McExternDecl *)realloc(rt->externs, cap * sizeof(McExternDecl));
        if (!grown) return -1;
        rt->externs = grown;
        rt->extern_cap = cap;
    }
    e = &rt->externs[rt->extern_count];
    memset(e, 0, sizeof(*e));
    e->name = strdup(name);
    e->symbol = strdup(symbol);
    e->dylib = strdup(dylib);
    e->mode = mode;
    e->platform = platform;
    if (!e->name || !e->symbol || !e->dylib) {
        free(e->name); free(e->symbol); free(e->dylib);
        return -1;
    }
    rt->extern_count++;
    return 0;
}

static int codegen_runtime_add_call(CodegenRuntime *rt, uint32_t code_off,
                                    uint32_t rel_width, const char *symbol,
                                    const char *dylib) {
    CodegenExternalCall *grown;
    CodegenExternalCall *c;
    if (!rt || !symbol) return -1;
    if (rt->call_count >= rt->call_cap) {
        size_t cap = rt->call_cap ? rt->call_cap * 2 : 32;
        grown = (CodegenExternalCall *)realloc(rt->calls, cap * sizeof(CodegenExternalCall));
        if (!grown) return -1;
        rt->calls = grown;
        rt->call_cap = cap;
    }
    c = &rt->calls[rt->call_count];
    c->code_offset = code_off;
    c->rel_width = rel_width;
    c->symbol = strdup(symbol ? symbol : "");
    c->dylib = strdup(dylib ? dylib : "System");
    if (!c->symbol || !c->dylib) {
        free((void *)c->symbol); free((void *)c->dylib);
        return -1;
    }
    rt->call_count++;
    return 0;
}

static int codegen_runtime_add_zone_fixup(CodegenRuntime *rt, uint64_t code_off,
                                          uint64_t target_off, int is_pulse) {
    McZoneFixup *grown;
    if (!rt) return -1;
    if (rt->zone_fixup_count >= rt->zone_fixup_cap) {
        size_t cap = rt->zone_fixup_cap ? rt->zone_fixup_cap * 2 : 32;
        grown = (McZoneFixup *)realloc(rt->zone_fixups, cap * sizeof(McZoneFixup));
        if (!grown) return -1;
        rt->zone_fixups = grown;
        rt->zone_fixup_cap = cap;
    }
    rt->zone_fixups[rt->zone_fixup_count].code_off = code_off;
    rt->zone_fixups[rt->zone_fixup_count].target_off = target_off;
    rt->zone_fixups[rt->zone_fixup_count].is_pulse = is_pulse;
    rt->zone_fixups[rt->zone_fixup_count].form = 0;
    rt->zone_fixup_count++;
    return 0;
}

/* Copy an @link value, removing one layer of quotes.  Binary symbols often
 * contain `_`, which is forbidden in Aethelium identifiers; quoting the symbol
 * keeps the lexer out of the way without weakening the language rule. */
static void mc_link_copy_value(char *dst, size_t dst_size,
                               const char *v0, const char *v1) {
    while (v0 < v1 && isspace((unsigned char)*v0)) v0++;
    while (v1 > v0 && isspace((unsigned char)v1[-1])) v1--;
    if (v1 - v0 >= 2 && ((v0[0] == '"' && v1[-1] == '"') ||
                         (v0[0] == '\'' && v1[-1] == '\''))) {
        v0++;
        v1--;
    }
    {
        size_t n = (size_t)(v1 - v0);
        if (n >= dst_size) n = dst_size - 1;
        memcpy(dst, v0, n);
        dst[n] = '\0';
    }
}

/* Parse @link(dylib: \System, symbol: \write) into its fields.
 *
 * Accepted keys:
 *   dylib:   Darwin logical dylib / install name
 *   dll:     Windows loader name (user32 / user32.dll)
 *   library: platform-neutral logical library
 *   static:  static-library logical name (the blob is appended to ActFlow)
 *   symbol:  binary symbol
 */
static int mc_parse_link_attribute(const char *attr, char *dylib, size_t dylib_size,
                                   char *symbol, size_t symbol_size,
                                   int *out_mode, int *out_platform) {
    const char *open;
    const char *p;
    char logical[128];
    int mode = 1;
    int platform = 0;
    if (!attr || !dylib || !symbol || dylib_size == 0 || symbol_size == 0) return -1;
    if (strncasecmp(attr, "@link", 5) != 0) return -1;
    dylib[0] = '\0';
    symbol[0] = '\0';
    logical[0] = '\0';
    open = strchr(attr, '(');
    if (!open) {
        if (out_mode) *out_mode = mode;
        if (out_platform) *out_platform = platform;
        return 0;
    }
    p = open + 1;
    while (*p && *p != ')') {
        const char *comma = strchr(p, ',');
        const char *end = comma ? comma : p + strlen(p);
        const char *sep = NULL;
        const char *q;
        for (q = p; q < end; q++) {
            if (*q == ':' || *q == '=') { sep = q; break; }
        }
        if (sep) {
            const char *k0 = p;
            const char *k1 = sep;
            const char *v0 = sep + 1;
            const char *v1 = end;
            char key[32];
            size_t kn;
            while (k0 < k1 && isspace((unsigned char)*k0)) k0++;
            while (k1 > k0 && isspace((unsigned char)k1[-1])) k1--;
            while (v0 < v1 && isspace((unsigned char)*v0)) v0++;
            while (v1 > v0 && (isspace((unsigned char)v1[-1]) || v1[-1] == ')')) v1--;
            kn = (size_t)(k1 - k0);
            if (kn >= sizeof(key)) kn = sizeof(key) - 1;
            memcpy(key, k0, kn);
            key[kn] = '\0';
            if (v0 < v1 && *v0 == '\\') v0++;
            while (v0 < v1 && isspace((unsigned char)*v0)) v0++;
            if (strcasecmp(key, "dylib") == 0) {
                mc_link_copy_value(dylib, dylib_size, v0, v1);
                platform = 1;
            } else if (strcasecmp(key, "dll") == 0) {
                mc_link_copy_value(dylib, dylib_size, v0, v1);
                platform = 2;
            } else if (strcasecmp(key, "library") == 0) {
                mc_link_copy_value(dylib, dylib_size, v0, v1);
            } else if (strcasecmp(key, "static") == 0) {
                mc_link_copy_value(logical, sizeof(logical), v0, v1);
                mode = 2;
            } else if (strcasecmp(key, "symbol") == 0) {
                mc_link_copy_value(symbol, symbol_size, v0, v1);
            }
        }
        p = comma ? comma + 1 : end;
    }
    if (mode == 2 && logical[0]) {
        snprintf(dylib, dylib_size, "%s", logical);
    }
    if (out_mode) *out_mode = mode;
    if (out_platform) *out_platform = platform;
    return 0;
}

static int codegen_collect_externs(CodeGenerator *gen, ASTNode *ast) {
    int i;
    if (!gen || !gen->runtime || !ast) return 0;
    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        const char *name;
        char dylib[128];
        char symbol[AETHEL_ABI_SYMBOL_MAX];
        int mode = 1;
        int platform = 0;
        int a;
        if (!decl || decl->type != AST_FUNC_DECL || !decl->data.func_decl.is_extern) continue;
        name = decl->data.func_decl.name;
        if (!name) continue;
        snprintf(dylib, sizeof(dylib), "System");
        snprintf(symbol, sizeof(symbol), "%s", name);
        for (a = 0; a < decl->data.func_decl.attr_count; a++) {
            if (decl->data.func_decl.attributes[a] &&
                strncasecmp(decl->data.func_decl.attributes[a], "@link", 5) == 0) {
                char parsed_dylib[128];
                char parsed_symbol[AETHEL_ABI_SYMBOL_MAX];
                int parsed_mode = 1;
                int parsed_platform = 0;
                if (mc_parse_link_attribute(decl->data.func_decl.attributes[a],
                                            parsed_dylib, sizeof(parsed_dylib),
                                            parsed_symbol, sizeof(parsed_symbol),
                                            &parsed_mode, &parsed_platform) == 0) {
                    if (parsed_dylib[0]) snprintf(dylib, sizeof(dylib), "%s", parsed_dylib);
                    if (parsed_symbol[0]) snprintf(symbol, sizeof(symbol), "%s", parsed_symbol);
                    mode = parsed_mode;
                    platform = parsed_platform;
                }
            }
        }
        if (codegen_runtime_add_extern(gen->runtime, name, symbol, dylib, mode, platform) != 0) {
            snprintf(gen->error, sizeof(gen->error), "out of memory collecting extern '%s'", name);
            return -1;
        }
    }
    return 0;
}

typedef struct {
    AETBGenerator *aetb;
    McBuf code;                     /* 存放 ActFlow 机器码 */
    McBuf truth;                    /* 存放 ConstantTruth 数据 */
    McTruthFixup *truth_fixups;     /* 存放对 ConstantTruth 的重定位记录 */
    size_t truth_fixup_count;
    size_t truth_fixup_cap;
    McFuncSymbol *funcs;
    size_t func_count;
    size_t func_cap;
    McFuncAddrFixup *func_addr_fixups;   /* 函数地址前向引用修正表 */
    size_t func_addr_fixup_count;
    size_t func_addr_fixup_cap;
    McCallFixup *calls;
    size_t call_count;
    size_t call_cap;
    McLabel *labels;
    size_t label_count;
    size_t label_cap;
    McBranchFixup *branches;
    size_t branch_count;
    size_t branch_cap;
    int has_explicit_return;
    size_t current_func_start;
    uint64_t entry_point;
    int machine_bits;
    const char *target_isa;
    int in_hardware_block;
    int in_win_block;
    int in_sys_block;               /* 存放对 SYS 块环境判定（内核态） */
    McSymbol *local_symbols;
    size_t local_symbol_count;
    size_t local_symbol_cap;
    McSymbol *const_symbols;
    size_t const_symbol_count;
    size_t const_symbol_cap;
    McSymbol *global_symbols;
    size_t global_symbol_count;
    size_t global_symbol_cap;
    McStructInfo *structs;
    size_t struct_count;
    size_t struct_cap;
    int pending_cs_valid;
    uint16_t pending_cs_selector;
    /* R-47: bit i is set once the current function has bound physical register i
     * with a `reg<"X">` declaration (or a bare `reg<"X"> = ...` store). The
     * lvalue-store sequences must never use a bound register as their scratch.
     * The set is per-function and conservative: a binding is never removed. */
    uint32_t bound_reg_mask;
    int32_t stack_allocated;
    int32_t planned_local_bytes;
    /* RSP % 16 at a normal statement point in the current function body:
     * 0 for a framed function (push rbp + 16-byte-rounded locals), 8 for a
     * frameless one (naked/ROM/syscall gates).  The Windows x64 call sequence
     * needs it to place the 32-byte home space and still align the call. */
    int func_rsp_parity;
    int target_format;
    int current_func_is_efi;
    /* SD-1: the declared return type of the function currently being emitted.
     * `return <expr>` truncates the accumulator to this width, so a narrow return
     * can never carry a neighbour's bytes back to the caller. */
    const char *current_func_return_type;
    int32_t uefi_system_table_offset;
    /* === 新增：支持 break 的最内层循环退出 label === */
    int break_label;
    /* SD-8: the innermost loop's CONTINUE target.  For a `while` loop that is the
     * loop head (the condition), so `continue` re-tests it.  -1 means "no loop in
     * scope": `continue` and `break` are then hard errors, never silent no-ops
     * (the backend used to fall through `default: return 0`, so every `continue`
     * in AethelOS Stage-1's parser became a jump to the next instruction). */
    int continue_label;
    uint64_t pulse_memory_size;    /* 新增：代表 PulseMemory (BSS) 段的大小 */
    /* First hard codegen error, with source line. Set by mc_error() and folded
     * into the CodeGenerator error message by the top-level emitter, so a
     * compiler-generated diagnostic names the offending symbol and line instead
     * of surfacing as a generic "Failed to emit function machine code" (T2.0.3,
     * closes R-02: undefined value/address symbols must never become `mov rax,0`). */
    char err[640];   /* CR-10: long-enough for the resolved-path hints; 256 truncated them */
    /* CR-1: set as soon as a *type name* is rejected (an array length that is
     * empty, zero, negative, or followed by junk).  A separate flag from `err[0]`
     * because several type-size queries are pure lookups whose callers have no
     * failure return; this flag lets the emitter refuse to write an artifact at
     * all instead of rounding a rejected type up to 8 bytes. */
    int type_name_error;
    /* Function signatures (name, return type, parameter types), collected once
     * before any body is emitted.  Both back-ends need them for two things that
     * were previously guessed: the scalar class of a call expression (so
     * `print(f())` knows f returns a Double) and implicit argument conversion
     * (`f(3)` where the parameter is a Double).  The strings are owned by the
     * AST, which outlives this context. */
    struct McFuncSig *func_sigs;
    size_t func_sig_count;
    size_t func_sig_cap;
    /* Hosted-runtime bookkeeping owned by CodeGenerator. */
    CodegenRuntime *runtime;
} McCtx;
/* ---------------- 替换结束 ---------------- */

typedef enum {
    MC_SC_UNKNOWN = 0,   /* type not nameable here: no vote */
    MC_SC_UINT,          /* unsigned integer / pointer / address */
    MC_SC_SINT,          /* signed integer */
    MC_SC_BOOL,          /* 0/1 predicate, unsigned */
    MC_SC_F32,           /* 32-bit IEEE-754 single */
    MC_SC_F64            /* 64-bit IEEE-754 double */
} McScalarClass;
static McScalarClass mc_expr_scalar_class(McCtx *ctx, ASTNode *expr);
static McScalarClass mc_scalar_class_from_type_name(const char *type_name);

/* Record the first hard codegen error together with its source line.
 *
 * Only the first error is kept: a single undefined symbol can be referenced from
 * several places, and the useful diagnostic is the first occurrence, not a
 * cascade. The message is folded into the CodeGenerator error by the top-level
 * emitter (see mc.emitter error handling). */
static void mc_error(McCtx *ctx, const ASTNode *node, const char *fmt, ...) {
    va_list args;
    size_t used;
    if (!ctx || ctx->err[0]) return;
    va_start(args, fmt);
    vsnprintf(ctx->err, sizeof(ctx->err), fmt, args);
    va_end(args);
    used = strlen(ctx->err);
    if (node && used + 16 < sizeof(ctx->err)) {
        snprintf(ctx->err + used, sizeof(ctx->err) - used, " (line %d)", node->line);
    }
}

/* ============================================================================
 * CR-10: an lvalue that does not resolve is a HARD error, never a dropped store.
 *
 * `AetheOS/Complete/src/Hardware/input/Keybd.ae`'s `keybd/bind()` wrote
 *
 *     g/keybd/ring/page/upcall\abi = KEYBD/UPCL/ABI     // '/' where '\' was meant
 *
 * `g/keybd/ring/page/upcall` is not a declared global, so the address builder
 * failed, and the assignment emitter threw the store away and returned SUCCESS:
 * the function emitted NONE of its eight ring-header stores, the header stayed
 * all-zero, the kernel refused the binding with `Err/Args r=0x20` and the entire
 * keyboard chain was dead -- with rc=0 and, because `mc_error` only surfaces when
 * emission fails, no printed diagnostic either.
 *
 * Every path that gives up on an assignment target now reports here.  The helper
 * also recognises the exact authoring mistake: when a DECLARED global is a proper
 * separator-prefix of the unresolved path, the suggestion is spelled out
 * (`g/keybd/ring/page\upcall\abi`), which is the fix the author has to make.
 * ========================================================================== */
static void mc_lvalue_separator_hint(McCtx *ctx, const char *path, const char *suffix,
                                     char *out, size_t out_sz) {
    int i;
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!ctx || !path || !*path) return;
    for (i = 0; i < ctx->global_symbol_count; i++) {
        const char *n = ctx->global_symbols[i].name;
        size_t len;
        if (!n) continue;
        len = strlen(n);
        if (len == 0 || strncmp(path, n, len) != 0) continue;
        if (path[len] != '/' && path[len] != '\\') continue;
        snprintf(out, out_sz,
                 " -- did you mean '%s\\%s%s'? '%s' is a declared global of type '%s', so this "
                 "looks like '/' where '\\' was meant",
                 n, path + len + 1, (suffix && *suffix) ? suffix : "", n,
                 ctx->global_symbols[i].type_name ? ctx->global_symbols[i].type_name : "?");
        return;
    }
}

static void mc_lvalue_error(McCtx *ctx, const ASTNode *node, const char *target,
                            const char *decl_type, const char *why, const char *hint) {
    char msg[640];
    size_t used;
    if (ctx) ctx->type_name_error = 1;   /* sticky: the emitter refuses the artifact */
    snprintf(msg, sizeof(msg), "cannot resolve '%s': %s%s%s%s%s",
             (target && *target) ? target : "<expression>",
             why ? why : "the name is not declared here",
             decl_type ? " (declared type '" : "",
             decl_type ? decl_type : "",
             decl_type ? "')" : "",
             (hint && *hint) ? hint : "");
    used = strlen(msg);
    if (used + 80 < sizeof(msg)) {
        snprintf(msg + used, sizeof(msg) - used,
                 " [CR-10: an unresolved name is a hard error, not a silent no-op]");
    }
    mc_error(ctx, node, "%s", msg);
}


static int mc_emit_mov_acc_arg(McCtx *ctx, int arg_idx);
static int mc_emit_mov_acc_from_reg_id(McCtx *ctx, int reg_id);
static int mc_emit_load_acc_from_stack(McCtx *ctx, int32_t stack_offset);
static int mc_emit_expr(McCtx *ctx, ASTNode *expr);
static int mc_emit_mov_acc_imm(McCtx *ctx, int64_t v);
static int mc_emit_expr_a64(McCtx *ctx, ASTNode *expr);
static int mc_emit_stmt_a64(McCtx *ctx, ASTNode *stmt);
static int mc_emit_compound_assignment(McCtx *ctx, ASTNode *stmt);
static int mc_emit_coerce_acc_to_type(McCtx *ctx, McScalarClass from, const char *target_type_name);
static int mc_emit_condition(McCtx *ctx, ASTNode *expr);
static int mc_emit_x86_jcc_label(McCtx *ctx, uint8_t cc, int label_id);
static int mc_emit_function_a64(McCtx *ctx, ASTNode *decl);
static int mc_emit_embed_blob_and_lea_reg(McCtx *ctx, const uint8_t *blob, size_t blob_len, int dst_reg_low3);
static int mc_patch_u32(McBuf *b, size_t off, uint32_t v);
static McStructInfo *mc_find_struct(McCtx *ctx, const char *name);
static uint32_t mc_type_size_from_name(McCtx *ctx, const char *type_name);
static uint32_t mc_array_elem_size_from_type_name(McCtx *ctx, const char *type_name, uint32_t fallback_size);
static int mc_symbol_pointer_base_to_rax(McCtx *ctx, const McSymbol *sym);
static int mc_symbol_base_addr_to_rax(McCtx *ctx, const McSymbol *sym);
static int mc_emit_address_of_access(McCtx *ctx, ASTNode *access, const char **field_type_out, uint32_t *field_size_out);
static int mc_build_access_path(ASTNode *node, char *buf, size_t buf_sz);
static int mc_emit_indexed_address(McCtx *ctx, ASTNode *access);
static McSymbol *mc_find_symbol(McSymbol *symbols, size_t count, const char *name);
static McStructField *mc_find_struct_field(McStructInfo *st, const char *field_name);
static int mc_eval_const_expr(McCtx *ctx, ASTNode *expr, uint64_t *out);
static uint64_t mc_const_coerce_bits(uint64_t value, McScalarClass from, const char *type_name);
static int mc_x86_movq_xmm_gpr(McCtx *ctx, int xmm, int gpr, int to_xmm);
static int mc_x86_movd_xmm_gpr(McCtx *ctx, int xmm, int gpr, int to_xmm);
static int mc_x86_ucomis(McCtx *ctx, int is_double, int l, int r);
static uint32_t mc_type_size_from_name(McCtx *ctx, const char *type_name);
static const char *mc_expr_runtime_type_name(McCtx *ctx, ASTNode *expr);

static const char *mc_access_runtime_type_name(McCtx *ctx, ASTNode *access);
/* CR-6: balanced `cast<...>` unwrapping and bracket matching, shared by the
 * type-size / element-size / deref-width queries. */
static const char *mc_unwrap_type_text(const char *type_name, char *out, size_t out_sz);
static const char *mc_matching_gt(const char *start);
static uint32_t mc_find_or_add_extern_symbol(AETBGenerator *aetb, const char *name);
/* SD-1 (silent-defect round): the static type of an expression, and the width of
 * the scalar a pointer expression points at.  Both are pure queries: they emit no
 * code and have no side effects, so a width decision can be made before the
 * operand is materialised in RAX. */
static const char *mc_static_type_name(McCtx *ctx, ASTNode *expr);
static uint32_t mc_deref_scalar_width(McCtx *ctx, ASTNode *operand);
static const char *mc_reference_type_name(McCtx *ctx, ASTNode *ref);
static int mc_emit_deref_load(McCtx *ctx, uint32_t width);
static int mc_emit_truncate_acc_to_type(McCtx *ctx, const char *type_name);


/* core/toolsC/compiler/src/middleend/codegen/aec_codegen.c */
static int mc_record_truth_addr_fixup(McCtx *ctx, size_t truth_off, int dst_reg_low3);
static int mc_record_pulse_mem_addr_fixup(McCtx *ctx, size_t pulse_off, int dst_reg_low3);

static int mc_emit_global_addr(McCtx *ctx, const McSymbol *sym, int dst_reg_low3) {
    if (!ctx || !sym || (sym->kind != MC_SYM_GLOBAL && sym->kind != MC_SYM_PULSE_MEM)) return -1;
    if (sym->kind == MC_SYM_PULSE_MEM) {
        return mc_record_pulse_mem_addr_fixup(ctx, (size_t)sym->const_value, dst_reg_low3);
    }
    return mc_record_truth_addr_fixup(ctx, (size_t)sym->const_value, dst_reg_low3);
}

#define RELOC_PC32 2u

static int mc_reserve(McBuf *b, size_t add) {
    size_t need;
    uint8_t *grown;
    if (!b) return -1;
    need = b->size + add;
    if (need <= b->cap) return 0;
    if (b->cap == 0) b->cap = 256;
    while (b->cap < need) {
        if (b->cap > SIZE_MAX / 2) return -1;
        b->cap *= 2;
    }
    grown = (uint8_t *)realloc(b->data, b->cap);
    if (!grown) return -1;
    b->data = grown;
    return 0;
}

static int mc_emit_u8(McBuf *b, uint8_t v) {
    if (mc_reserve(b, 1) != 0) return -1;
    b->data[b->size++] = v;
    return 0;
}

static int mc_emit_u16(McBuf *b, uint16_t v) {
    if (mc_reserve(b, 2) != 0) return -1;
    b->data[b->size + 0] = (uint8_t)(v & 0xFFu);
    b->data[b->size + 1] = (uint8_t)((v >> 8) & 0xFFu);
    b->size += 2;
    return 0;
}

static int mc_emit_u32(McBuf *b, uint32_t v) {
    if (mc_reserve(b, 4) != 0) return -1;
    b->data[b->size + 0] = (uint8_t)(v & 0xFFu);
    b->data[b->size + 1] = (uint8_t)((v >> 8) & 0xFFu);
    b->data[b->size + 2] = (uint8_t)((v >> 16) & 0xFFu);
    b->data[b->size + 3] = (uint8_t)((v >> 24) & 0xFFu);
    b->size += 4;
    return 0;
}

static int mc_emit_u64(McBuf *b, uint64_t v) {
    int i;
    if (mc_reserve(b, 8) != 0) return -1;
    for (i = 0; i < 8; i++) {
        b->data[b->size + (size_t)i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
    }
    b->size += 8;
    return 0;
}

static int mc_emit_a64_insn(McBuf *b, uint32_t insn) {
    return mc_emit_u32(b, insn);
}

static uint32_t mc_read_u32(const McBuf *b, size_t off) {
    if (!b || off + 4 > b->size) return 0;
    return (uint32_t)b->data[off + 0] |
           ((uint32_t)b->data[off + 1] << 8) |
           ((uint32_t)b->data[off + 2] << 16) |
           ((uint32_t)b->data[off + 3] << 24);
}

static int mc_is_aarch64(const McCtx *ctx) {
    return ctx && ctx->target_isa && strcmp(ctx->target_isa, "aarch64") == 0;
}

static int mc_emit_a64_push_reg(McCtx *ctx, int reg_id) {
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, 16)) != 0) return -1;
    return mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(reg_id, 31, 0, 8));
}

static int mc_emit_a64_pop_reg(McCtx *ctx, int reg_id) {
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(reg_id, 31, 0, 8)) != 0) return -1;
    return mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, 16));
}

static int mc_emit_a64_move_reg(McCtx *ctx, int dst_reg, int src_reg) {
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    return mc_emit_a64_insn(&ctx->code, a64_insn_mov_reg(dst_reg, src_reg));
}

static int mc_emit_a64_load_imm_reg(McCtx *ctx, int dst_reg, uint64_t value) {
    int shift;
    if (!ctx || !mc_is_aarch64(ctx) || dst_reg < 0 || dst_reg > 31) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_movz(dst_reg, (uint16_t)(value & 0xFFFFu), 0)) != 0) return -1;
    for (shift = 16; shift <= 48; shift += 16) {
        uint16_t chunk = (uint16_t)((value >> shift) & 0xFFFFu);
        if (chunk != 0) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_movk(dst_reg, chunk, shift)) != 0) return -1;
        }
    }
    return 0;
}

static int mc_emit_a64_adjust_reg_imm(McCtx *ctx, int dst_reg, int src_reg, int32_t delta) {
    uint32_t remaining;
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    if (delta == 0) return mc_emit_a64_move_reg(ctx, dst_reg, src_reg);
    if (mc_emit_a64_move_reg(ctx, dst_reg, src_reg) != 0) return -1;
    remaining = (uint32_t)(delta < 0 ? -delta : delta);
    while (remaining > 0) {
        uint16_t chunk = (remaining > 4095u) ? 4095u : (uint16_t)remaining;
        if (delta < 0) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(dst_reg, dst_reg, chunk)) != 0) return -1;
        } else {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(dst_reg, dst_reg, chunk)) != 0) return -1;
        }
        remaining -= chunk;
    }
    return 0;
}

static int mc_emit_a64_stack_addr(McCtx *ctx, int dst_reg, int32_t stack_offset) {
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    return mc_emit_a64_adjust_reg_imm(ctx, dst_reg, 29, stack_offset);
}

static int mc_emit_a64_memop_disp(McCtx *ctx, int is_load, int rt, int rn, int32_t disp, int width_bytes) {
    int scratch;
    uint32_t aligned_unit;
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    if (width_bytes == 1 || width_bytes == 2) {
        if (disp >= 0 && disp <= 4095) {
            return mc_emit_a64_insn(&ctx->code,
                                    is_load ? (width_bytes == 1 ? a64_insn_ldrb_imm(rt, rn, (uint16_t)disp)
                                                                : a64_insn_ldrh_imm(rt, rn, (uint16_t)disp))
                                            : (width_bytes == 1 ? a64_insn_strb_imm(rt, rn, (uint16_t)disp)
                                                                : a64_insn_strh_imm(rt, rn, (uint16_t)disp)));
        }
        width_bytes = 8;
    }
    aligned_unit = (width_bytes == 4) ? 4u : 8u;
    if (disp >= 0 && ((uint32_t)disp % aligned_unit) == 0) {
        uint32_t scaled = (uint32_t)disp / aligned_unit;
        if (scaled <= 4095u) {
            return mc_emit_a64_insn(&ctx->code,
                                    is_load ? a64_insn_ldr_imm(rt, rn, (uint32_t)disp, width_bytes)
                                            : a64_insn_str_imm(rt, rn, (uint32_t)disp, width_bytes));
        }
    }
    if (disp >= -256 && disp <= 255) {
        return mc_emit_a64_insn(&ctx->code,
                                is_load ? a64_insn_ldur(rt, rn, disp, width_bytes)
                                        : a64_insn_stur(rt, rn, disp, width_bytes));
    }
    scratch = (rn == 9 || rt == 9) ? 10 : 9;
    if (mc_emit_a64_adjust_reg_imm(ctx, scratch, rn, disp) != 0) return -1;
    return mc_emit_a64_insn(&ctx->code,
                            is_load ? a64_insn_ldr_imm(rt, scratch, 0, width_bytes)
                                    : a64_insn_str_imm(rt, scratch, 0, width_bytes));
}

/* Does this type spelling denote a pointer/view rather than a value? */
static int mc_a64_type_text_is_ptr(const char *t) {
    if (!t) return 0;
    return strncmp(t, "ptr<", 4) == 0 || strncmp(t, "view<", 5) == 0 ||
           strncmp(t, "[*]", 3) == 0 || t[0] == '*';
}

/* Struct type denoted by a type spelling (`S`, `ptr<S>`, `view<S>`, `[*]S`,
 * `*S`), or NULL when it is not a struct.  `is_ptr` reports whether the
 * spelling is one of the pointer forms. */
static McStructInfo *mc_a64_struct_from_type_text(McCtx *ctx, const char *type_name, int *is_ptr) {
    char buf[256];
    const char *t;
    const char *inner;
    if (is_ptr) *is_ptr = 0;
    if (!ctx || !type_name) return NULL;
    t = mc_unwrap_type_text(type_name, buf, sizeof(buf));
    if (!t) return NULL;
    if (mc_a64_type_text_is_ptr(t)) {
        char elem[128];
        const char *end;
        size_t len;
        if (is_ptr) *is_ptr = 1;
        if (strncmp(t, "ptr<", 4) == 0) inner = t + 4;
        else if (strncmp(t, "view<", 5) == 0) inner = t + 5;
        else if (strncmp(t, "[*]", 3) == 0) inner = t + 3;
        else inner = t + 1;
        end = (inner[-1] == '<') ? mc_matching_gt(inner) : NULL;
        len = (end && end > inner) ? (size_t)(end - inner) : strlen(inner);
        if (len == 0 || len >= sizeof(elem)) return NULL;
        memcpy(elem, inner, len);
        elem[len] = '\0';
        return mc_find_struct(ctx, elem);
    }
    return mc_find_struct(ctx, t);
}

/* Emit into X0 the address of a struct-valued lvalue, resolving a whole
 * `a\b\c` / `p\a[i]` path, and return the struct type of that value.
 *
 * The single-level `mc_resolve_access_layout` takes AST_IDENT bases only, so
 * `command\rect\x` used to fall through to "load 0" (and a nested store was
 * dropped) on AArch64: the nested access must first materialise the address of
 * `command\rect` (base + 8) and then add `\x`'s offset.  This resolver does
 * that recursively.  `*st_out` may be NULL when the value's type is unknown. */
static int mc_emit_a64_struct_base(McCtx *ctx, ASTNode *node, McStructInfo **st_out) {
    if (st_out) *st_out = NULL;
    if (!ctx || !node) return -1;
    if (node->type == AST_IDENT) {
        const char *name = node->data.ident.name;
        McSymbol *sym;
        McStructInfo *st;
        int is_ptr = 0;
        if (!name) return -1;
        sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
        if (!sym) sym = mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, name);
        if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, name);
        if (!sym || !sym->type_name) return -1;
        st = mc_a64_struct_from_type_text(ctx, sym->type_name, &is_ptr);
        if (is_ptr) {
            if (mc_symbol_pointer_base_to_rax(ctx, sym) != 0) return -1;
        } else {
            if (mc_symbol_base_addr_to_rax(ctx, sym) != 0) return -1;
        }
        if (st_out) *st_out = st;
        return 0;
    }
    if (node->type == AST_ACCESS) {
        const char *member = node->data.access.member;
        if (member && strcmp(member, "[index]") == 0) {
            if (mc_emit_indexed_address(ctx, node) != 0) return -1;
            if (st_out) {
                const char *tn = mc_access_runtime_type_name(ctx, node);
                *st_out = tn ? mc_a64_struct_from_type_text(ctx, tn, NULL) : NULL;
            }
            return 0;
        }
        {
            McStructInfo *parent = NULL;
            McStructField *field;
            if (mc_emit_a64_struct_base(ctx, node->data.access.object, &parent) != 0) return -1;
            if (!parent || !member) return -1;
            field = mc_find_struct_field(parent, member);
            if (!field) return -1;
            if (field->offset != 0 &&
                mc_emit_a64_adjust_reg_imm(ctx, 0, 0, (int32_t)field->offset) != 0) return -1;
            if (mc_a64_type_text_is_ptr(field->type_name)) {
                if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(0, 0, 0, 8)) != 0) return -1;
            }
            if (st_out) *st_out = mc_a64_struct_from_type_text(ctx, field->type_name, NULL);
            return 0;
        }
    }
    return -1;
}

static int mc_patch_a64_adr(McBuf *b, size_t insn_off, int32_t byte_disp) {
    uint32_t insn;
    uint32_t rd;
    if (!b || insn_off + 4 > b->size) return -1;
    if (byte_disp < -(1 << 20) || byte_disp >= (1 << 20)) return -1;
    insn = mc_read_u32(b, insn_off);
    rd = insn & 31u;
    return mc_patch_u32(b, insn_off, a64_insn_adr((int)rd, byte_disp));
}

static int mc_patch_a64_b26(McBuf *b, size_t insn_off, int64_t target_off) {
    int64_t disp_words;
    uint32_t insn;
    if (!b || insn_off + 4 > b->size) return -1;
    disp_words = (target_off - (int64_t)insn_off) / 4;
    if (((target_off - (int64_t)insn_off) & 3) != 0) return -1;
    if (disp_words < -(1 << 25) || disp_words >= (1 << 25)) return -1;
    insn = mc_read_u32(b, insn_off);
    if ((insn & 0xFC000000u) == 0x94000000u) {
        return mc_patch_u32(b, insn_off, a64_insn_bl((int32_t)disp_words));
    }
    return mc_patch_u32(b, insn_off, a64_insn_b((int32_t)disp_words));
}

static int mc_patch_a64_b19(McBuf *b, size_t insn_off, int64_t target_off, int is_cbz) {
    int64_t disp_words;
    uint32_t insn;
    uint32_t rt;
    uint32_t cond;
    if (!b || insn_off + 4 > b->size) return -1;
    disp_words = (target_off - (int64_t)insn_off) / 4;
    if (((target_off - (int64_t)insn_off) & 3) != 0) return -1;
    if (disp_words < -(1 << 18) || disp_words >= (1 << 18)) return -1;
    insn = mc_read_u32(b, insn_off);
    if (is_cbz) {
        rt = insn & 31u;
        return mc_patch_u32(b, insn_off, a64_insn_cbz((int)rt, (int32_t)disp_words, 1));
    }
    cond = insn & 0xFu;
    return mc_patch_u32(b, insn_off, a64_insn_b_cond((int)cond, (int32_t)disp_words));
}

static int mc_emit_mov_dx_imm(McCtx *ctx, uint16_t port) {
    if (!ctx) return -1;
    if (ctx->machine_bits == 16) {
        if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1; /* mov dx, imm16 */
        return mc_emit_u16(&ctx->code, port);
    }
    if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1; /* mov edx, imm32 */
    return mc_emit_u32(&ctx->code, (uint32_t)port);
}

/* SD-4 -- load a 16-bit port number into DX for `in al,dx` / `out dx,al`.
 *
 * This MUST carry the 0x66 operand-size prefix.  `BA imm16` without it is a
 * 4-byte `mov edx, imm32`, which consumes the following `EC`/`EE` as immediate
 * bytes: the `in`/`out` is never executed and the whole `aefs/diag/*` channel
 * becomes a silent no-op.  Measured before the fix (ndisasm -b64):
 *     BA FD 03 EC 0F  ->  mov edx,0xfec03fd     (intended mov dx,0x3FD; in al,dx)
 *     BA F8 03 EE 48  ->  mov edx,0x48ee03f8   (intended mov dx,0x3F8; out dx,al)
 *
 * In 16-bit mode the operand size is already 16, so no prefix is needed. */
static int mc_emit_mov_dx_imm_prefixed(McCtx *ctx, uint16_t port) {
    if (!ctx) return -1;
    if (ctx->machine_bits != 16) {
        if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* operand size: DX, not EDX */
    }
    if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;     /* mov dx, imm16 */
    return mc_emit_u16(&ctx->code, port);
}

static int mc_emit_out_dx_al_imm(McCtx *ctx, uint16_t port, uint8_t val) {
    if (mc_emit_mov_dx_imm(ctx, port) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xB0) != 0) return -1; /* mov al, imm8 */
    if (mc_emit_u8(&ctx->code, val) != 0) return -1;
    return mc_emit_u8(&ctx->code, 0xEE); /* out dx, al */
}

static int mc_emit_in_al_dx(McCtx *ctx, uint16_t port) {
    if (mc_emit_mov_dx_imm(ctx, port) != 0) return -1;
    return mc_emit_u8(&ctx->code, 0xEC); /* in al, dx */
}

static int mc_emit_vga_text_mode_init(McCtx *ctx) {
    static const uint8_t vga_seq[5] = {0x03,0x00,0x03,0x00,0x02};
    static const uint8_t vga_crtc[25] = {
        0x5F,0x4F,0x50,0x82,0x55,0x81,0xBF,0x1F,0x00,0x4F,0x0D,0x0E,0x00,
        0x00,0x00,0x50,0x9C,0x8E,0x8F,0x28,0x1F,0x96,0xB9,0xA3,0xFF
    };
    static const uint8_t vga_gc[9]  = {0x00,0x00,0x00,0x00,0x00,0x10,0x0E,0x00,0xFF};
    static const uint8_t vga_ac[21] = {
        0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,
        0x0C,0x00,0x0F,0x08,0x00
    };
    size_t i;
    if (!ctx) return -1;

    if (mc_emit_out_dx_al_imm(ctx, 0x3C2, 0x67) != 0) return -1; /* misc */

    /* [修复点1]：必须先对 Sequencer 进行同步复位，否则时钟计算异常导致窗口不展开 */
    if (mc_emit_out_dx_al_imm(ctx, 0x3C4, 0x00) != 0) return -1;
    if (mc_emit_out_dx_al_imm(ctx, 0x3C5, 0x01) != 0) return -1;

    for (i = 0; i < 5; i++) {
        if (mc_emit_out_dx_al_imm(ctx, 0x3C4, (uint8_t)i) != 0) return -1;
        if (mc_emit_out_dx_al_imm(ctx, 0x3C5, vga_seq[i]) != 0) return -1;
    }

    if (mc_emit_out_dx_al_imm(ctx, 0x3D4, 0x11) != 0) return -1;
    if (mc_emit_out_dx_al_imm(ctx, 0x3D5, (uint8_t)(vga_crtc[0x11] & 0x7F)) != 0) return -1;

    for (i = 0; i < 25; i++) {
        if (mc_emit_out_dx_al_imm(ctx, 0x3D4, (uint8_t)i) != 0) return -1;
        /* [修复点2]：vga_crtc 索引 0x14 已从错误的 0x40 修正为标准的 0x1F，关闭破坏窗口宽度的双字模式 */
        if (mc_emit_out_dx_al_imm(ctx, 0x3D5, vga_crtc[i]) != 0) return -1;
    }

    for (i = 0; i < 9; i++) {
        if (mc_emit_out_dx_al_imm(ctx, 0x3CE, (uint8_t)i) != 0) return -1;
        if (mc_emit_out_dx_al_imm(ctx, 0x3CF, vga_gc[i]) != 0) return -1;
    }

    for (i = 0; i < 21; i++) {
        if (mc_emit_in_al_dx(ctx, 0x3DA) != 0) return -1; /* reset flip-flop */
        if (mc_emit_out_dx_al_imm(ctx, 0x3C0, (uint8_t)i) != 0) return -1;
        if (mc_emit_out_dx_al_imm(ctx, 0x3C0, vga_ac[i]) != 0) return -1;
    }
    if (mc_emit_in_al_dx(ctx, 0x3DA) != 0) return -1;
    if (mc_emit_out_dx_al_imm(ctx, 0x3C0, 0x20) != 0) return -1; /* enable display */
    return 0;
}

static int mc_patch_rel32(McBuf *b, size_t off, int32_t disp) {
    if (!b || off + 4 > b->size) return -1;
    b->data[off + 0] = (uint8_t)(disp & 0xFF);
    b->data[off + 1] = (uint8_t)((disp >> 8) & 0xFF);
    b->data[off + 2] = (uint8_t)((disp >> 16) & 0xFF);
    b->data[off + 3] = (uint8_t)((disp >> 24) & 0xFF);
    return 0;
}

static int mc_patch_rel16(McBuf *b, size_t off, int16_t disp) {
    if (!b || off + 2 > b->size) return -1;
    b->data[off + 0] = (uint8_t)(disp & 0xFF);
    b->data[off + 1] = (uint8_t)((disp >> 8) & 0xFF);
    return 0;
}

static int mc_patch_u16(McBuf *b, size_t off, uint16_t v) {
    if (!b || off + 2 > b->size) return -1;
    b->data[off + 0] = (uint8_t)(v & 0xFFu);
    b->data[off + 1] = (uint8_t)((v >> 8) & 0xFFu);
    return 0;
}

static int mc_patch_u32(McBuf *b, size_t off, uint32_t v) {
    if (!b || off + 4 > b->size) return -1;
    b->data[off + 0] = (uint8_t)(v & 0xFFu);
    b->data[off + 1] = (uint8_t)((v >> 8) & 0xFFu);
    b->data[off + 2] = (uint8_t)((v >> 16) & 0xFFu);
    b->data[off + 3] = (uint8_t)((v >> 24) & 0xFFu);
    return 0;
}

static int mc_patch_u64(McBuf *b, size_t off, uint64_t v) {
    int i;
    if (!b || off + 8 > b->size) return -1;
    for (i = 0; i < 8; i++) {
        b->data[off + (size_t)i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
    }
    return 0;
}

static int mc_word_bytes(const McCtx *ctx) {
    if (!ctx) return 8;
    if (ctx->machine_bits == 16) return 2;
    if (ctx->machine_bits == 32) return 4;
    return 8;
}

static int mc_is_x64(const McCtx *ctx) {
    return ctx && ctx->machine_bits == 64 && !mc_is_aarch64(ctx);
}

static int mc_reg_id_from_name(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "eax") == 0) return 0;
    if (strcmp(name, "ecx") == 0) return 1;
    if (strcmp(name, "edx") == 0) return 2;
    if (strcmp(name, "ebx") == 0) return 3;
    if (strcmp(name, "rax") == 0) return 0;
    if (strcmp(name, "rcx") == 0) return 1;
    if (strcmp(name, "rdx") == 0) return 2;
    if (strcmp(name, "rbx") == 0) return 3;
    if (strcmp(name, "rsp") == 0) return 4;
    if (strcmp(name, "rbp") == 0) return 5;
    if (strcmp(name, "rsi") == 0) return 6;
    if (strcmp(name, "rdi") == 0) return 7;
    if (strcmp(name, "r8") == 0) return 8;
    if (strcmp(name, "r9") == 0) return 9;
    if (strcmp(name, "r10") == 0) return 10;
    if (strcmp(name, "r11") == 0) return 11;
    if (strcmp(name, "r12") == 0) return 12;
    if (strcmp(name, "r13") == 0) return 13;
    if (strcmp(name, "r14") == 0) return 14;
    if (strcmp(name, "r15") == 0) return 15;
    return -1;
}

static int mc_parse_reg_pseudo(const char *ident_name, char *out_reg, size_t out_sz) {
    const char *lt;
    const char *gt;
    size_t len;
    if (!ident_name || !out_reg || out_sz == 0) return -1;
    if (strncmp(ident_name, "reg<", 4) != 0) return -1;
    lt = ident_name + 4;
    gt = strchr(lt, '>');
    if (!gt) return -1;
    len = (size_t)(gt - lt);
    if (len == 0 || len + 1 > out_sz) return -1;
    memcpy(out_reg, lt, len);
    out_reg[len] = '\0';
    return mc_reg_id_from_name(out_reg) >= 0 ? 0 : -1;
}

static int mc_parse_reg_pseudo_any(const char *ident_name, char *out_reg, size_t out_sz) {
    const char *lt;
    const char *gt;
    size_t len;
    if (!ident_name || !out_reg || out_sz == 0) return -1;
    if (strncmp(ident_name, "reg<", 4) != 0) return -1;
    lt = ident_name + 4;
    gt = strchr(lt, '>');
    if (!gt) return -1;
    len = (size_t)(gt - lt);
    if (len == 0 || len + 1 > out_sz) return -1;
    memcpy(out_reg, lt, len);
    out_reg[len] = '\0';
    return 0;
}

static int mc_vec_reg_id_from_name(const char *name) {
    if (!name) return -1;
    if (strncmp(name, "ymm", 3) == 0) {
        const char *n = name + 3;
        if (*n >= '0' && *n <= '9') {
            int id = atoi(n);
            if (id >= 0 && id <= 15) return id;
        }
    }
    return -1;
}

static int mc_emit_modrm_disp8(McBuf *b, uint8_t modrm_base, int32_t disp) {
    if (mc_emit_u8(b, modrm_base | 0x40) != 0) return -1;
    return mc_emit_u8(b, (uint8_t)disp);
}

static int mc_emit_modrm_disp32(McBuf *b, uint8_t modrm_base, int32_t disp) {
    if (mc_emit_u8(b, modrm_base | 0x80) != 0) return -1;
    return mc_emit_u32(b, (uint32_t)disp);
}

static int mc_emit_store_reg_to_base_disp(McCtx *ctx, int base_reg_id, int src_reg_id, int32_t disp) {
    uint8_t rex = 0x48;
    uint8_t modrm;
    if (!ctx || !mc_is_x64(ctx) || base_reg_id < 0 || base_reg_id > 15 || src_reg_id < 0 || src_reg_id > 15) return -1;
    if (src_reg_id > 7) rex |= 0x04; /* R */
    if (base_reg_id > 7) rex |= 0x01; /* B */
    modrm = (uint8_t)(((src_reg_id & 0x7) << 3) | (base_reg_id & 0x7));
    if (mc_emit_u8(&ctx->code, rex) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
    if (disp >= -128 && disp <= 127) {
        if (mc_emit_u8(&ctx->code, (uint8_t)(0x40 | modrm)) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)disp);
    }
    if (mc_emit_u8(&ctx->code, (uint8_t)(0x80 | modrm)) != 0) return -1;
    return mc_emit_u32(&ctx->code, (uint32_t)disp);
}

static int mc_emit_load_acc_from_rax_disp(McCtx *ctx, int32_t disp, uint32_t width) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        int access_width = (width <= 4) ? 4 : 8;
        return mc_emit_a64_memop_disp(ctx, 1, 0, 0, disp, access_width);
    }
    
    if (ctx->machine_bits == 16) {
        if (mc_emit_u8(&ctx->code, 0x93) != 0) return -1; /* xchg ax, bx */
        uint8_t opcode = (width == 1) ? 0x8A : 0x8B;
        if (mc_emit_u8(&ctx->code, opcode) != 0) return -1;
        
        if (disp == 0) {
            if (mc_emit_u8(&ctx->code, 0x07) != 0) return -1; /* [bx], ax/al */
        } else if (disp >= -128 && disp <= 127) {
            if (mc_emit_u8(&ctx->code, 0x47) != 0) return -1;
            if (mc_emit_u8(&ctx->code, (uint8_t)disp) != 0) return -1;
        } else {
            if (mc_emit_u8(&ctx->code, 0x87) != 0) return -1;
            if (mc_emit_u16(&ctx->code, (uint16_t)disp) != 0) return -1;
        }
        
        /* 若为读取字节(Int8)，需要补齐高位以清空垃圾数据 */
        if (width == 1) {
            if (mc_emit_u8(&ctx->code, 0x30) != 0) return -1; /* xor ah, ah */
            if (mc_emit_u8(&ctx->code, 0xE4) != 0) return -1;
        }
        return 0;
    }
    
    if (ctx->machine_bits == 32) {
        switch (width) {
            case 1:
                if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0) return -1;
                if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
                return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
            case 2:
                if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB7) != 0) return -1;
                if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
                return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
            default:
                if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
                if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
                return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
        }
    }
    
    /* 64位模式 */
    switch (width) {
        case 1:
            if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0) return -1;
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
        case 2:
            if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB7) != 0) return -1;
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
        case 4:
            if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
        case 8:
        default:
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
    }
}

static int __attribute__((unused)) mc_emit_store_acc_to_rax_disp(McCtx *ctx, int32_t disp, uint32_t width) {
    if (!ctx || !mc_is_x64(ctx)) return -1;
    switch (width) {
        case 1:
            if (mc_emit_u8(&ctx->code, 0x88) != 0) return -1; /* mov [rax+disp], al */
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
        case 2:
            if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0) return -1; /* mov [rax+disp], ax */
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
        case 4:
            if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1; /* mov [rax+disp], eax */
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
        case 8:
        default:
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0) return -1; /* mov [rax+disp], rax */
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x00, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x00, disp);
    }
}

static int mc_emit_store_rcx_to_rax_disp(McCtx *ctx, int32_t disp, uint32_t width) {
    if (!ctx) return -1;
    
    if (ctx->machine_bits == 16) {
        /* 16位实模式下，AX 不能作为内存寻址的基址寄存器 [AX] 是非法的。
         * 必须先交换到 BX，即：xchg ax, bx -> mov [bx], cx -> xchg ax, bx */
        if (mc_emit_u8(&ctx->code, 0x93) != 0) return -1; /* xchg ax, bx */
        uint8_t opcode = (width == 1) ? 0x88 : 0x89;
        if (mc_emit_u8(&ctx->code, opcode) != 0) return -1;
        
        if (disp == 0) {
            if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1; /* [bx], cx/cl */
        } else if (disp >= -128 && disp <= 127) {
            if (mc_emit_u8(&ctx->code, 0x4F) != 0) return -1; /* [bx+disp8] */
            if (mc_emit_u8(&ctx->code, (uint8_t)disp) != 0) return -1;
        } else {
            if (mc_emit_u8(&ctx->code, 0x8F) != 0) return -1; /* [bx+disp16] */
            if (mc_emit_u16(&ctx->code, (uint16_t)disp) != 0) return -1;
        }
        return mc_emit_u8(&ctx->code, 0x93); /* xchg ax, bx */
    }
    
    if (ctx->machine_bits == 32) {
        switch (width) {
            case 1:
                if (mc_emit_u8(&ctx->code, 0x88) != 0) return -1; /* mov [eax+disp], cl */
                if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x08, disp);
                return mc_emit_modrm_disp32(&ctx->code, 0x08, disp);
            case 2:
                if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
                if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x08, disp);
                return mc_emit_modrm_disp32(&ctx->code, 0x08, disp);
            default:
                if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
                if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x08, disp);
                return mc_emit_modrm_disp32(&ctx->code, 0x08, disp);
        }
    }
    
    /* 64位模式 */
    switch (width) {
        case 1:
            if (mc_emit_u8(&ctx->code, 0x88) != 0) return -1;
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x08, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x08, disp);
        case 2:
            if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x08, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x08, disp);
        case 4:
            if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x08, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x08, disp);
        case 8:
        default:
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
            if (disp >= -128 && disp <= 127) return mc_emit_modrm_disp8(&ctx->code, 0x08, disp);
            return mc_emit_modrm_disp32(&ctx->code, 0x08, disp);
    }
}

/* ===========================================================================
 * R-47: a live `reg<"X">` binding must survive the lvalue-store sequences.
 *
 * Every lvalue store moves the already-evaluated right-hand side off the stack
 * into memory with
 *
 *     <value> -> RAX ; push rax ; <address> -> RAX ; pop SCRATCH ; mov [rax], SCRATCH
 *
 * That sequence needs one general-purpose scratch register, and it used to be
 * hard-coded to RCX (`pop rcx`; `mov [rax], rcx`). But `var v: reg<"rcx", UInt64>`
 * aliases the *physical* RCX, so the store silently destroyed a live binding: the
 * next `mov rax, rcx` -- the codegen for reading `reg<"rcx">` -- then yielded the
 * value of the previous store instead of the hardware register. In AethelOS that
 * turned
 *
 *     var ret/rip: reg<"rcx", UInt64>
 *     g/cpu/0\syscall/rcx = ret/rip      // must capture SYSCALL's return RIP
 *
 * into "store the address of a global", and `sysretq` returned to that kernel
 * address (#PF -> #DF, R-47). The same hazard applies to ANY bound register, so
 * the scratch is chosen outside the set of registers this function has bound.
 *
 * Scope: these two helpers serve all four `mc_emit_store_rcx_to_rax_disp` call
 * sites (global struct path, `[index]`, member/field, plain global). Registers
 * that are bound are skipped, in a fixed preference order, so the emitted bytes
 * are unchanged for every function that binds nothing (all pre-existing corpus
 * and ISA goldens). If every candidate is bound the sequence keeps RCX but hands
 * it back with `push rcx` / `pop rcx`, so a live binding is never lost.
 *
 * The candidate pool is deliberately just {RCX, R10}: the two registers this
 * backend already uses as expression scratch (RCX for arithmetic/logic, R10 for
 * comparisons since R-38). Adding RDX/RDI/RSI would destroy the ICC four-register
 * matrix inputs (`RAX`=EightCC, `RDI`=op1, `RSI`=ctrl, `RDX`=op2) at exactly the
 * point where `syscall/entry` has not saved them yet; adding RBX/R8-R15 would be
 * new scratch pressure on the registers the ICC ABI reserves.
 *
 * Not covered here (same defect family, different site, registered separately):
 * RAX is the accumulator plus the address base, so a live `reg<"rax">` binding
 * still cannot survive a store/expression (R-39), and the arithmetic/shift
 * scratch helpers still borrow RCX inside an expression (R-38 family).
 * =========================================================================== */
static int mc_reg_is_bound(const McCtx *ctx, int reg_id) {
    if (!ctx || reg_id < 0 || reg_id > 15) return 0;
    return (ctx->bound_reg_mask & (1u << reg_id)) != 0;
}

static void mc_note_reg_binding(McCtx *ctx, int reg_id) {
    if (!ctx || reg_id < 0 || reg_id > 15) return;
    ctx->bound_reg_mask |= (1u << reg_id);
}

/* R-54：这里原本有两个"可以借用 R8–R15"的辅助函数
 * （`mc_emit_store_scratch_to_rax_disp` 支持 REX.R 编码、`mc_emit_pop_reg_id`
 * 支持 pop r8–r15）。它们存在的唯一理由是把 R10 当存储 scratch —— 而那正是
 * 摧毁 EightCC 弹性扩展寄存器通道的元凶（见 mc_store_guard_begin 的说明）。
 * 删除它们，而不是留着不用：只要这样的编码器还在，下一个需要 scratch 的人
 * 就会再一次伸手去拿 R10。 */

/* ---------------------------------------------------------------------------
 * R-47 store guard: the three calls bracket the emission of an lvalue store.
 *
 *   mc_store_guard_begin(ctx, &g);            // before the right-hand side
 *       <value> -> RAX
 *       push rax                              // save the value
 *       <address> -> RAX
 *   mc_store_guard_commit(ctx, &g, disp, w);  // pop the value, move it to memory
 *   mc_store_guard_end(ctx, &g);              // restore anything we protected
 *
 * The sequence destroys RAX (it ends up holding the destination address) and
 * needs a scratch register to carry the value into memory. Both are hazards for a
 * live `reg<"X">` binding:
 *
 *   * RCX (or whatever scratch is picked) must not be a bound register, so the
 *     scratch is chosen outside `bound_reg_mask`;
 *   * RAX is destroyed by every store, so if `reg<"rax">` is live-bound the whole
 *     sequence is wrapped in `push rax` / `pop rax`.
 *
 * The RAX guard is what makes the AethelOS entry possible at all: `RAX` carries
 * the incoming EightCC intent while `RCX` carries SYSCALL's return RIP, and the
 * store that captures RCX must not destroy RAX on its way. Without it, the later
 * `g/cpu/0\syscall/intent = intent/reg` (a `mov rax, rax` read) stored the
 * previous store's destination address -- a kernel address (R-39/R-47).
 *
 * If every candidate scratch is bound as well, RCX is saved and restored around
 * the sequence instead (`push rcx` in begin, `pop rcx` in end): a live binding is
 * never destroyed no matter how many registers the function binds.
 * ------------------------------------------------------------------------- */
typedef struct {
    int rcx_guarded;   /* RCX was pushed; end must pop it */
    int scratch;       /* always RCX; kept explicit so commit() has one shape */
} McStoreGuard;

/* R-54：scratch 池里**只剩 RCX**。
 *
 * R-47 当年把池子设成 {RCX, R10}，理由是"这两个寄存器本后端已经在当表达式
 * scratch 用"。但 R10 属于 EightCC 弹性扩展寄存器组（RBX/RBP/R8–R15）
 * （docs/design/AethelOS内核直接调用规范设计-EightCC.md §1.2、
 * AethelOS/docs/ICC.md §2：`RBX/RBP/R8–R15` 在 ICC 路径上必须全程保持），所以
 * "把 R10 当 scratch" 与 ICC 契约直接冲突：`syscall/entry` 的**第一条存储**
 * （`g/cpu/0\syscall/rcx = ret/rip`）会因为 RCX 已被 `reg<"rcx">` 绑定而改用
 * `pop r10`，于是用户态刚装进 R10 的扩展操作数还没被内核读一眼就被左操作数覆盖。
 *
 * 现在池子只允许包含"ICC 四寄存器矩阵之外、且本后端可以合法借用的"寄存器：
 *   * RAX/RDI/RSI/RDX —— ICC 入参矩阵，禁用；
 *   * RBX/RBP/R8–R15 —— 弹性扩展寄存器组，禁用；
 *   * RSP —— 栈指针，禁用；
 *   * RCX —— SYSCALL 硬件写入返回 RIP，进门后必然被显式保存，是唯一的合法 scratch。
 * RCX 若被本函数用 `reg<"rcx">` 绑定成活通道，就 `push rcx` / `pop rcx` 保护它：
 * 活跃绑定永远不会被摧毁，代价是两条指令，而不是毁掉一个 ICC 通道。 */
static int mc_store_guard_begin(McCtx *ctx, McStoreGuard *g) {
    if (!ctx || !g) return -1;
    g->rcx_guarded = 0;
    g->scratch = 1 /*rcx*/;
    if (!mc_is_x64(ctx)) return 0;   /* 16/32-bit keeps the historical RCX scratch */
    if (mc_reg_is_bound(ctx, 1)) {
        if (mc_emit_u8(&ctx->code, 0x51) != 0) return -1;   /* push rcx: protect the binding */
        g->rcx_guarded = 1;
    }
    return 0;
}

/* `pop rcx ; mov [rax+disp], rcx`. RAX must already hold the address. */
static int mc_store_guard_commit(McCtx *ctx, const McStoreGuard *g, int32_t disp, uint32_t width) {
    if (!ctx || !g) return -1;
    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;   /* pop rcx (value) */
    return mc_emit_store_rcx_to_rax_disp(ctx, disp, width);
}

static int mc_store_guard_end(McCtx *ctx, const McStoreGuard *g) {
    if (!ctx || !g) return -1;
    if (g->rcx_guarded && mc_emit_u8(&ctx->code, 0x59) != 0) return -1;   /* restore live RCX */
    return 0;
}

static const char *mc_trim_type_prefixes(const char *type_name) {
    while (type_name && *type_name == ' ') type_name++;
    if (!type_name) return NULL;
    if (strncmp(type_name, "@volatile ", 10) == 0) return type_name + 10;
    return type_name;
}

/* ============================================================================
 * CR-1: array lengths are parsed with base 0, and a bad length is FATAL.
 *
 * `mc_type_size_from_name` used `strtoul(p, &next, 10)`, i.e. it only understood
 * decimal counts, and then silently coerced `count == 0` to 1.  AethelOS declares
 * its page-sized structures in hex (`gap: [0x3C0]UInt8` in
 * Complete/src/Hardware/input/Keybd.ae), so `0x3C0` parsed as the decimal prefix
 * "0" -> count 0 -> coerced to 1 byte.  Consequence measured in the product: the
 * `Keybd/Ring/Page` layout came out 0x882 instead of 0x1100, `\chars` landed at
 * +0x441 instead of +0x800, `add rax,0x441` appeared 9 times, and the global
 * `g/keybd/queue` was placed *inside* the character ring.  Nothing reported it:
 * rc=0 and a silently wrong artifact.
 *
 * Three defects in one expression, all closed here:
 *   1. the radix (base 10)         -> base 0: decimal, 0x hex, 0b binary, 0 octal;
 *   2. "unparseable" == "0"        -> a length must be a number, and must be > 0;
 *   3. trailing junk swallowed     -> `[16Q]` used to mean 16; now it is an error.
 *
 * A rejected length is a hard diagnostic (`mc_error` + `ctx->type_name_error`),
 * never a silent 1 and never a silent 8.
 * ========================================================================== */
static int mc_parse_array_count_text(const char *inner, size_t len, uint32_t *out) {
    char buf[64];
    const char *p;
    char *next;
    unsigned long long product = 1;
    int factors = 0;
    if (!inner || !out || len == 0 || len >= sizeof(buf)) return -1;
    memcpy(buf, inner, len);
    buf[len] = '\0';
    p = buf;
    for (;;) {
        unsigned long long factor;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') break;
        if (*p == '*') return -1;                       /* leading or doubled '*' */
        errno = 0;
        factor = strtoull(p, &next, 0);                 /* CR-1: radix self-detecting */
        if (next == p) return -1;                       /* no digits at all */
        if (errno == ERANGE || factor == 0) return -1;  /* a length is never 0 */
        if (factor > 0xFFFFFFFFull) return -1;
        if (product > 0xFFFFFFFFull / factor) return -1;
        product *= factor;
        factors++;
        p = next;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '*') { p++; continue; }
        if (*p != '\0') return -1;                      /* trailing junk: `[16Q]` */
    }
    if (factors == 0 || product == 0) return -1;
    *out = (uint32_t)product;
    return 0;
}

static void mc_type_name_error(McCtx *ctx, const char *type_name, const char *why) {
    if (ctx) ctx->type_name_error = 1;
    mc_error(ctx, NULL, "invalid type '%s': %s",
             type_name ? type_name : "<null>", why);
}

static uint32_t mc_type_size_from_name(McCtx *ctx, const char *type_name) {
    const char *t = mc_trim_type_prefixes(type_name);
    char unwrapped[256];
    if (!t) return 8;

    /* CR-6: `cast<T>` / `cast<ptr<T>>` are *cast spellings*, not type names.  The
     * type a value declared from one of them has is T (or ptr<T>).  Without this,
     * every query fell through to the 8-byte "unknown type" default -- so a
     * `let v = cast<UInt8>(x)` carried width 8 wherever its inferred type was
     * consulted.  Unwrapping never recurses through this function. */
    if (strncmp(t, "cast<", 5) == 0) {
        const char *u = mc_unwrap_type_text(t, unwrapped, sizeof(unwrapped));
        if (u && u != t) t = u;
    }

    if (t[0] == '[') {
        const char *rbracket = strchr(t, ']');
        uint32_t count = 0;
        uint32_t elem_size;
        if (!rbracket) {
            mc_type_name_error(ctx, t, "array type without a closing ']'");
            return 0;
        }
        if (rbracket == t + 1) {
            mc_type_name_error(ctx, t, "empty array length; write a non-zero count, "
                                       "e.g. [0x3C0] or [16*4]");
            return 0;
        }
        if (mc_parse_array_count_text(t + 1, (size_t)(rbracket - t - 1), &count) != 0) {
            mc_type_name_error(ctx, t, "invalid array length; write a non-zero count "
                                       "(decimal or 0x-prefixed), e.g. [0x3C0] or [16*4] "
                                       "-- a failed parse is never treated as 1");
            return 0;
        }
        elem_size = mc_type_size_from_name(ctx, rbracket + 1);
        if (elem_size == 0) {
            /* the element type was already diagnosed */
            mc_type_name_error(ctx, t, "array element type is invalid or zero-sized");
            return 0;
        }
        if (count > 0xFFFFFFFFu / elem_size) {
            mc_type_name_error(ctx, t, "array is larger than 4 GiB");
            return 0;
        }
        return count * elem_size;
    }
    
    if (strcmp(t, "UInt8") == 0 || strcmp(t, "Int8") == 0 ||
        strcmp(t, "u8") == 0 || strcmp(t, "i8") == 0 ||
        strcmp(t, "Bool") == 0 || strcmp(t, "bool") == 0) return 1;
    if (strcmp(t, "UInt16") == 0 || strcmp(t, "Int16") == 0 ||
        strcmp(t, "u16") == 0 || strcmp(t, "i16") == 0) return 2;
    /* Floating point has a real width: `Float` is IEEE-754 binary32 and
     * `Double`/`Float64` are binary64 (the same mapping zero_copy_view.c uses).
     * Falling through to the 8-byte default made a `Float` field occupy twice
     * its declared size in every struct/view layout. */
    if (strcmp(t, "Float") == 0 || strcmp(t, "Float32") == 0 ||
        strcmp(t, "float") == 0 || strcmp(t, "f32") == 0) return 4;
    if (strcmp(t, "Double") == 0 || strcmp(t, "Float64") == 0 ||
        strcmp(t, "double") == 0 || strcmp(t, "f64") == 0) return 8;
    if (strcmp(t, "UInt32") == 0 || strcmp(t, "Int32") == 0 ||
        strcmp(t, "u32") == 0 || strcmp(t, "i32") == 0) return 4;
    if (strcmp(t, "UInt64") == 0 || strcmp(t, "Int64") == 0 ||
        strcmp(t, "u64") == 0 || strcmp(t, "i64") == 0 ||
        strcmp(t, "PhysAddr") == 0 || strcmp(t, "VirtAddr") == 0) return 8;
    if (strncmp(t, "ptr<", 4) == 0 || strncmp(t, "view<", 5) == 0 || strncmp(t, "reg<", 4) == 0 || strncmp(t, "port<", 5) == 0) return 8;
    if (strncmp(t, "vector<", 7) == 0) {
        const char *comma = strrchr(t, ',');
        const char *gt = strrchr(t, '>');
        if (comma && gt && comma < gt) {
            /* CR-1: the same radix defect as `[N]T` -- `vector<T, 0x100>` used to
             * fall through to the 8-byte default because "0x100" parsed as 0. */
            char *vnext = NULL;
            uint32_t n;
            errno = 0;
            n = (uint32_t)strtoul(comma + 1, &vnext, 0);
            if (errno == ERANGE || vnext == comma + 1 || n == 0) {
                mc_type_name_error(ctx, t, "invalid vector length; write a non-zero count");
                return 0;
            }
            while (vnext && (*vnext == ' ' || *vnext == '\t')) vnext++;
            if (vnext && *vnext != '\0' && *vnext != '>') {
                mc_type_name_error(ctx, t, "invalid vector length; trailing characters "
                                           "after the count");
                return 0;
            }
            return n;
        }
    }
    
    if (ctx) {
        McStructInfo *st = mc_find_struct(ctx, t);
        if (st) {
            return st->byte_size;
        }
    }
    
    return 8;
}

static int mc_is_packed_struct(const ASTNode *decl) {
    int i;
    if (!decl || decl->type != AST_STRUCT_DECL) return 0;
    for (i = 0; i < decl->data.struct_decl.attr_count; i++) {
        const char *attr = decl->data.struct_decl.attributes ? decl->data.struct_decl.attributes[i] : NULL;
        if (attr && (strcmp(attr, "@packed") == 0 || strcmp(attr, "packed") == 0)) return 1;
    }
    return 0;
}

static int mc_align_up_u32(uint32_t *v, uint32_t align) {
    uint32_t mask;
    if (!v || align == 0) return -1;
    mask = align - 1;
    *v = (*v + mask) & ~mask;
    return 0;
}

static McSymbol* mc_find_symbol(McSymbol *symbols, size_t count, const char *name) {
    size_t i;
    if (!symbols || !name) return NULL;
    for (i = 0; i < count; i++) {
        if (symbols[i].name && strcmp(symbols[i].name, name) == 0) {
            return &symbols[i];
        }
    }
    return NULL;
}

static int mc_add_symbol(McSymbol **symbols,
                         size_t *count,
                         size_t *cap,
                         const McSymbol *sym) {
    McSymbol *grown;
    if (!symbols || !count || !cap || !sym || !sym->name) return -1;
    if (*count >= *cap) {
        *cap = (*cap == 0) ? 32 : (*cap * 2);
        grown = (McSymbol *)realloc(*symbols, *cap * sizeof(McSymbol));
        if (!grown) return -1;
        *symbols = grown;
    }
    (*symbols)[*count] = *sym;
    (*symbols)[*count].name = strdup(sym->name);
    if (!(*symbols)[*count].name) return -1;
    (*symbols)[*count].type_name = NULL;
    if (sym->type_name) {
        (*symbols)[*count].type_name = strdup(sym->type_name);
        if (!(*symbols)[*count].type_name) {
            free((*symbols)[*count].name);
            return -1;
        }
    }
    (*count)++;
    return 0;
}

static int mc_add_local_symbol(McCtx *ctx, const McSymbol *sym) {
    if (!ctx) return -1;
    return mc_add_symbol(&ctx->local_symbols, &ctx->local_symbol_count, &ctx->local_symbol_cap, sym);
}

static int mc_add_const_symbol(McCtx *ctx, const char *name, const char *type_name,
                               uint64_t value) {
    McSymbol sym;
    if (!ctx || !name) return -1;
    memset(&sym, 0, sizeof(sym));
    sym.name = (char *)name;
    sym.kind = MC_SYM_CONST;
    sym.const_value = value;
    /* The declared type is not decoration: constant folding must know whether
     * the stored bits are an integer or an IEEE-754 value, and which integer
     * signedness the expression has. */
    sym.type_name = (char *)type_name;
    return mc_add_symbol(&ctx->const_symbols, &ctx->const_symbol_count, &ctx->const_symbol_cap, &sym);
}

static int mc_add_global_symbol(McCtx *ctx, const char *name, const char *type_name, uint64_t truth_offset) {
    McSymbol sym;
    if (!ctx || !name) return -1;
    memset(&sym, 0, sizeof(sym));
    sym.name = (char *)name;
    sym.kind = MC_SYM_GLOBAL;
    sym.const_value = truth_offset;
    sym.type_name = (char *)type_name;
    return mc_add_symbol(&ctx->global_symbols, &ctx->global_symbol_count, &ctx->global_symbol_cap, &sym);
}

/* Look up a function's scalar signature (case-sensitive, exact name). */
static const McFuncSig *mc_find_func_sig(const McCtx *ctx, const char *name) {
    size_t i;
    if (!ctx || !name) return NULL;
    for (i = 0; i < ctx->func_sig_count; i++) {
        if (ctx->func_sigs[i].name && strcmp(ctx->func_sigs[i].name, name) == 0)
            return &ctx->func_sigs[i];
    }
    return NULL;
}

/* Register (or refresh) one function declaration's signature.  Called for every
 * AST_FUNC_DECL before any body is emitted, so forward references work too. */
static int mc_register_func_sig(McCtx *ctx, ASTNode *decl) {
    const char *name;
    const char *ret = NULL;
    const char **params = NULL;
    int n;
    int i;
    McFuncSig *slot;
    if (!ctx || !decl || decl->type != AST_FUNC_DECL || !decl->data.func_decl.name) return 0;
    name = decl->data.func_decl.name;
    if (decl->data.func_decl.return_type &&
        decl->data.func_decl.return_type->type == AST_TYPE) {
        ret = decl->data.func_decl.return_type->data.type.name;
    }
    n = decl->data.func_decl.param_count;
    if (n > 0) {
        params = calloc((size_t)n, sizeof(*params));
        if (!params) return -1;
        for (i = 0; i < n; i++) {
            ASTNode *p = decl->data.func_decl.params ? decl->data.func_decl.params[i] : NULL;
            if (p && p->type == AST_VAR_DECL && p->data.var_decl.type &&
                p->data.var_decl.type->type == AST_TYPE) {
                params[i] = p->data.var_decl.type->data.type.name;
            } else {
                params[i] = NULL;
            }
        }
    }
    slot = NULL;
    for (i = 0; i < (int)ctx->func_sig_count; i++) {
        if (ctx->func_sigs[i].name && strcmp(ctx->func_sigs[i].name, name) == 0) {
            slot = &ctx->func_sigs[i];
            break;
        }
    }
    if (!slot) {
        if (ctx->func_sig_count >= ctx->func_sig_cap) {
            size_t cap = ctx->func_sig_cap ? ctx->func_sig_cap * 2 : 32;
            McFuncSig *grown = realloc(ctx->func_sigs, cap * sizeof(*grown));
            if (!grown) { free(params); return -1; }
            ctx->func_sigs = grown;
            ctx->func_sig_cap = cap;
        }
        slot = &ctx->func_sigs[ctx->func_sig_count++];
        memset(slot, 0, sizeof(*slot));
    } else {
        free((void *)slot->param_types);
    }
    slot->name = name;
    slot->return_type = ret;
    slot->param_types = params;
    slot->param_count = n;
    return 0;
}

static void mc_reset_locals(McCtx *ctx) {
    size_t i;
    if (!ctx) return;
    for (i = 0; i < ctx->local_symbol_count; i++) {
        free(ctx->local_symbols[i].name);
        free(ctx->local_symbols[i].type_name);
    }
    free(ctx->local_symbols);
    ctx->local_symbols = NULL;
    ctx->local_symbol_count = 0;
    ctx->local_symbol_cap = 0;
    ctx->stack_allocated = 0;
    ctx->planned_local_bytes = 0;
    ctx->uefi_system_table_offset = 0;
    /* R-47: `reg<"X">` bindings are function-scoped; start each function clean. */
    ctx->bound_reg_mask = 0;
}

static McStructInfo *mc_find_struct(McCtx *ctx, const char *name) {
    size_t i;
    if (!ctx || !name) return NULL;
    name = mc_trim_type_prefixes(name);
    
    /* 仅保留全名精确匹配，禁止按后缀匹配结构体（防止 POINTER/STATE 与 DRIVE/STATE 混淆） */
    for (i = 0; i < ctx->struct_count; i++) {
        if (ctx->structs[i].name && strcmp(ctx->structs[i].name, name) == 0) {
            return &ctx->structs[i];
        }
    }
    
    return NULL;
}

/* 100% 修复版：严禁将带斜杠的完整字段名 (如 physical/start) 降维误匹配为 virtual/start */
static McStructField *mc_find_struct_field(McStructInfo *st, const char *field_name) {
    size_t i;
    if (!st || !field_name) return NULL;
    
    /* 1. 第一优先：全名精确匹配 */
    for (i = 0; i < st->field_count; i++) {
        if (st->fields[i].name && strcmp(st->fields[i].name, field_name) == 0) {
            return &st->fields[i];
        }
    }
    
    /* 2. 第二优先：前导符截断补偿 (修复 UEFI key\unicode/char 访问丢失的核心)
       由于 AST 传递含 \ 操作符的字段名可能残留符号，需要 +1 容错匹配 */
    for (i = 0; i < st->field_count; i++) {
        if (st->fields[i].name &&
            st->fields[i].name[0] != '\0' &&
            st->fields[i].name[1] != '\0' &&
            strcmp(st->fields[i].name + 1, field_name) == 0) {
            return &st->fields[i];
        }
    }

    /* 3. 第三优先：剥离泛型参数后缀匹配 */
    const char *lt = strchr(field_name, '<');
    if (lt) {
        static char base_fname[256];
        size_t len = (size_t)(lt - field_name);
        if (len < sizeof(base_fname)) {
            memcpy(base_fname, field_name, len);
            base_fname[len] = '\0';
            for (i = 0; i < st->field_count; i++) {
                if (st->fields[i].name && strcmp(st->fields[i].name, base_fname) == 0) {
                    return &st->fields[i];
                }
            }
        }
    }
    
    return NULL;
}

static int mc_add_struct_layout(McCtx *ctx, ASTNode *decl) {
    McStructInfo *grown_structs;
    McStructInfo *st;
    uint32_t offset = 0;
    uint32_t max_align = 1;
    int packed;
    int i;
    if (!ctx || !decl || decl->type != AST_STRUCT_DECL || !decl->data.struct_decl.name) return -1;
    if (mc_find_struct(ctx, decl->data.struct_decl.name)) return 0;
    if (ctx->struct_count >= ctx->struct_cap) {
        ctx->struct_cap = (ctx->struct_cap == 0) ? 16 : (ctx->struct_cap * 2);
        grown_structs = (McStructInfo *)realloc(ctx->structs, ctx->struct_cap * sizeof(McStructInfo));
        if (!grown_structs) return -1;
        ctx->structs = grown_structs;
    }
    st = &ctx->structs[ctx->struct_count];
    memset(st, 0, sizeof(*st));
    st->name = strdup(decl->data.struct_decl.name);
    if (!st->name) return -1;
    packed = mc_is_packed_struct(decl);
    for (i = 0; i < decl->data.struct_decl.field_count; i++) {
        const char *fname = decl->data.struct_decl.field_names ? decl->data.struct_decl.field_names[i] : NULL;
        ASTNode *ftype = decl->data.struct_decl.field_types ? decl->data.struct_decl.field_types[i] : NULL;
        const char *type_name = (ftype && ftype->type == AST_TYPE) ? ftype->data.type.name : NULL;
        uint32_t fsz = mc_type_size_from_name(ctx, type_name);
        uint32_t falign = fsz;
        McStructField *grown_fields;
        if (!fname) continue;
        /* CR-1: never build a layout from a type that was rejected (a zero-length
         * or unparseable array length).  Only fatal when the size query itself
         * recorded the error, so a genuinely empty struct is untouched. */
        if (ctx->type_name_error) {
            mc_error(ctx, decl, "struct '%s' field '%s' has an invalid type",
                     decl->data.struct_decl.name, fname);
            return -1;
        }
        
        if (type_name && mc_trim_type_prefixes(type_name)[0] == '[') {
            falign = mc_array_elem_size_from_type_name(ctx, type_name, 1);
        } else if (ctx && type_name && mc_find_struct(ctx, mc_trim_type_prefixes(type_name))) {
            falign = 8;
        }
        
        if (falign > 8) falign = 8;
        if (falign == 0) falign = 1;
        if (!packed) {
            if (mc_align_up_u32(&offset, falign) != 0) return -1;
            if (falign > max_align) max_align = falign;
        }
        if (st->field_count >= st->field_cap) {
            st->field_cap = (st->field_cap == 0) ? 16 : (st->field_cap * 2);
            grown_fields = (McStructField *)realloc(st->fields, st->field_cap * sizeof(McStructField));
            if (!grown_fields) return -1;
            st->fields = grown_fields;
        }
        st->fields[st->field_count].name = strdup(fname);
        if (!st->fields[st->field_count].name) return -1;
        st->fields[st->field_count].offset = offset;
        st->fields[st->field_count].size = fsz;
        st->fields[st->field_count].elem_size = mc_array_elem_size_from_type_name(ctx, type_name, fsz);
        st->fields[st->field_count].type_name = type_name ? strdup(type_name) : NULL;
        if (type_name && !st->fields[st->field_count].type_name) return -1;
        st->field_count++;
        offset += fsz;
    }
    if (!packed && max_align > 1) {
        if (mc_align_up_u32(&offset, max_align) != 0) return -1;
    }
    st->byte_size = offset;
    ctx->struct_count++;
    return 0;
}

static const char *mc_extract_struct_name_from_type(const char *type_name, const char *prefix) {
    size_t plen;
    const char *start;
    const char *end;
    static char buf[256];
    if (!type_name || !prefix) return NULL;
    type_name = mc_trim_type_prefixes(type_name);
    plen = strlen(prefix);
    if (strncmp(type_name, prefix, plen) != 0) return NULL;
    start = type_name + plen;
    /* 修复：使用 strrchr 寻找最外层的闭合括号 '>'，正确支持嵌套泛型 */
    end = strrchr(start, '>');
    if (!end || end <= start) return NULL;
    if ((size_t)(end - start) >= sizeof(buf)) return NULL;
    memcpy(buf, start, (size_t)(end - start));
    buf[end - start] = '\0';
    return buf;
}

static int mc_emit_access_base_object(McCtx *ctx, ASTNode *obj, const char *member_suffix,
                                       const char **struct_name_out) {
    McSymbol *sym;
    const char *type_name;
    const char *struct_name;
    const char *field_type = NULL;
    uint32_t field_size = 0;

    if (!ctx || !obj || !struct_name_out) return -1;

    /* 1. 物理标识符解析：支持本地、全局以及控制/段/原生指针符号 */
    if (obj->type == AST_IDENT && obj->data.ident.name) {
        sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj->data.ident.name);
        if (!sym) {
            sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, obj->data.ident.name);
        }
        if (!sym || !sym->type_name) {
            /* CR-10: the base of `X\field` names nothing that is declared here.
             * This is reachable from a read and from an assignment target; in both
             * cases the address cannot exist, so it is a hard error. */
            char hint[320];
            char suffix[160];
            if (member_suffix && *member_suffix) snprintf(suffix, sizeof(suffix), "\\%s", member_suffix);
            else suffix[0] = '\0';
            mc_lvalue_separator_hint(ctx, obj->data.ident.name, suffix, hint, sizeof(hint));
            mc_lvalue_error(ctx, obj, obj->data.ident.name, NULL,
                            "no local, global, register or field of that name exists here", hint);
            return -1;
        }
        type_name = mc_trim_type_prefixes(sym->type_name);
        struct_name = mc_extract_struct_name_from_type(type_name, "ptr<");
        if (!struct_name) struct_name = mc_extract_struct_name_from_type(type_name, "view<");
        if (!struct_name && type_name[0] == '*') struct_name = type_name + 1;
        if (!struct_name && strncmp(type_name, "[*]", 3) == 0) struct_name = type_name + 3;
        if (struct_name) {
            if (mc_symbol_pointer_base_to_rax(ctx, sym) != 0) return -1;
            *struct_name_out = struct_name;
            return 0;
        }
        if (mc_find_struct(ctx, type_name)) {
            if (mc_symbol_base_addr_to_rax(ctx, sym) != 0) return -1;
            *struct_name_out = type_name;
            return 0;
        }
        return -1;
    }

    /* 2. 现代强转关系解析：支持 expr as ptr<T> / as *T */
    if (obj->type == AST_TYPECAST &&
        obj->data.typecast.target_type &&
        obj->data.typecast.target_type->type == AST_TYPE &&
        obj->data.typecast.target_type->data.type.name) {
        type_name = mc_trim_type_prefixes(obj->data.typecast.target_type->data.type.name);
        struct_name = mc_extract_struct_name_from_type(type_name, "ptr<");
        if (!struct_name) struct_name = mc_extract_struct_name_from_type(type_name, "view<");
        if (!struct_name && type_name[0] == '*') struct_name = type_name + 1;
        if (!struct_name && strncmp(type_name, "[*]", 3) == 0) struct_name = type_name + 3;
        if (!struct_name) return -1;
        /* SD-11b -- loud, never silent: `X as ptr<S>` where X is a struct OBJECT
         * (not an address) is not a meaningful cast.  `mc_emit_expr` materialises
         * the object's first word, so the "pointer" is the struct's own contents
         * and every `(...)\field` off it is a wrong address.  AetheOS does this
         * nowhere (all 297 real sites cast an address-typed name), so the emission
         * is left alone for now and the shape is simply made impossible to miss.
         * If the owner rules that `X as ptr<S>` means `&X`, this is the one place
         * to change. */
        {
            const char *operand_type = mc_static_type_name(ctx, obj->data.typecast.expr);
            int operand_is_struct_object = 0;
            if (operand_type) {
                const char *t = mc_trim_type_prefixes(operand_type);
                if (strncmp(t, "ptr<", 4) != 0 && strncmp(t, "view<", 5) != 0 &&
                    t[0] != '*' && strncmp(t, "[*]", 3) != 0 && mc_find_struct(ctx, t)) {
                    operand_is_struct_object = 1;
                }
            }
            if (operand_is_struct_object) {
                /* Owner ruling (SD-11b): casting a struct OBJECT to a pointer is a hard
                 * error -- the pointer value would be the object's first word, which is
                 * never what the author meant.  The message says what to write instead. */
                char hint[256];
                const char *obj_name =
                    (obj->data.typecast.expr->type == AST_IDENT &&
                     obj->data.typecast.expr->data.ident.name)
                        ? obj->data.typecast.expr->data.ident.name : "X";
                snprintf(hint, sizeof(hint),
                         "cannot cast the struct object '%s' to '%s' (SD-11b): the pointer "
                         "value would be taken from the object's first word instead of its "
                         "address; write `&%s` to take the object's address",
                         operand_type, type_name, obj_name);
                mc_error(ctx, obj, hint);
                return -1;
            }
        }
        if (mc_emit_expr(ctx, obj->data.typecast.expr) != 0) return -1;
        *struct_name_out = struct_name;
        return 0;
    }

    if (obj->type == AST_ACCESS) {
        /* 工业级修复：如果是数组/切片索引访问，例如 g/gdt[1]，我们需要通过 mc_emit_indexed_address 解析其基地址并提取结构体类型 */
        if (obj->data.access.member && strcmp(obj->data.access.member, "[index]") == 0) {
            if (mc_emit_indexed_address(ctx, obj) != 0) return -1;
            const char *elem_type = mc_access_runtime_type_name(ctx, obj);
            if (elem_type) {
                *struct_name_out = mc_trim_type_prefixes(elem_type);
                return 0;
            }
            return -1;
        }

        if (mc_emit_address_of_access(ctx, obj, &field_type, &field_size) != 0 || !field_type) {
            return -1;
        }
        type_name = mc_trim_type_prefixes(field_type);
        struct_name = mc_extract_struct_name_from_type(type_name, "ptr<");
        if (!struct_name) struct_name = mc_extract_struct_name_from_type(type_name, "view<");
        if (!struct_name && type_name[0] == '*') struct_name = type_name + 1;
        if (!struct_name && strncmp(type_name, "[*]", 3) == 0) struct_name = type_name + 3;
        if (struct_name) {
            if (mc_emit_load_acc_from_rax_disp(ctx, 0, field_size) != 0) return -1;
            *struct_name_out = struct_name;
            return 0;
        }
        if (mc_find_struct(ctx, type_name)) {
            *struct_name_out = type_name;
            return 0;
        }
    }

    /* 4. 传统函数型强转解析：支持 cast<ptr<T>>(xx) 及其所有指引变体 */
    if (obj->type == AST_CALL &&
        obj->data.call.func &&
        obj->data.call.func->type == AST_IDENT &&
        obj->data.call.func->data.ident.name) {
        
        const char *callee = obj->data.call.func->data.ident.name;
        
        if (strcmp(callee, "cast") == 0 || strcmp(callee, "ptr") == 0 ||
            strncmp(callee, "cast<", 5) == 0 || strncmp(callee, "ptr<", 4) == 0 ||
            strncmp(callee, "view<", 5) == 0) {
            
            if (obj->data.call.arg_count >= 1 && obj->data.call.args && obj->data.call.args[0]) {
                const char *lt = strchr(callee, '<');
                const char *gt = strrchr(callee, '>');
                
                if (lt && gt && gt > lt + 1) {
                    static char type_buf[256];
                    size_t len = (size_t)(gt - lt - 1);
                    
                    if (len < sizeof(type_buf)) {
                        memcpy(type_buf, lt + 1, len);
                        type_buf[len] = '\0';
                        
                        type_name = mc_trim_type_prefixes(type_buf);
                        struct_name = mc_extract_struct_name_from_type(type_name, "ptr<");
                        if (!struct_name) {
                            struct_name = mc_extract_struct_name_from_type(type_name, "view<");
                        }
                        if (!struct_name && type_name[0] == '*') struct_name = type_name + 1;
                        if (!struct_name && strncmp(type_name, "[*]", 3) == 0) struct_name = type_name + 3;
                        if (!struct_name && mc_find_struct(ctx, type_name)) {
                            struct_name = type_name;
                        }
                        
                        if (struct_name) {
                            if (mc_emit_expr(ctx, obj->data.call.args[0]) != 0) {
                                return -1;
                            }
                            *struct_name_out = struct_name;
                            return 0;
                        }
                    }
                }
            }
        }
    }

    return -1;
}

/* 100% 干净修复版：原位内联处理数组下标 ([index]) 与普通对象的基物理地址加载 */
static int mc_emit_address_of_access(McCtx *ctx, ASTNode *access, const char **field_type_out, uint32_t *field_size_out) {
    const char *struct_name = NULL;
    McStructInfo *st = NULL;
    McStructField *field = NULL;

    if (!ctx || !access || access->type != AST_ACCESS || !access->data.access.member) return -1;

    /* 1. 尝试通过标准类型匹配寻址。
     * SD-11b：基址解析器若记下**致命**诊断（mc_error），必须在这里失败 ——
     * 否则这个 `== 0` 判断会把硬报错**吞掉**，再落到"偏移 0"的兜底路径上，
     * 于是"硬报错"又变成了静默错代码。 */
    {
        int had_err = (ctx->err[0] != '\0');
        if (mc_emit_access_base_object(ctx, access->data.access.object, access->data.access.member,
                                       &struct_name) == 0 && struct_name) {
            st = mc_find_struct(ctx, struct_name);
            if (st) {
                field = mc_find_struct_field(st, access->data.access.member);
            }
        }
        if (!had_err && ctx->err[0]) return -1;
    }

    /* 3. 核心保护：若字段不在本地结构体表中（如外部 UEFI 协议接口），仍计算基地址到 RAX，使用默认偏移 0 */
    if (!field) {
        ASTNode *obj = access->data.access.object;
        int ok = -1;
        int this_is_index = (access->data.access.member &&
                             strcmp(access->data.access.member, "[index]") == 0);
        if (obj) {
            if (obj->type == AST_ACCESS && obj->data.access.member &&
                strcmp(obj->data.access.member, "[index]") == 0) {
                ok = mc_emit_indexed_address(ctx, obj);
            } else if (this_is_index) {
                /* SD-3b: `X[i]` whose element address could not be computed by
                 * mc_emit_indexed_address.  The fallback below materialises the
                 * base and DROPS the index -- which is only sound for a literal 0.
                 * Anything else is a silently wrong address, so it is reported. */
                int literal_zero = (access->data.access.index_expr &&
                                    access->data.access.index_expr->type == AST_LITERAL);
                if (literal_zero) {
                    ASTNode *ix = access->data.access.index_expr;
                    literal_zero = !ix->data.literal.is_float &&
                                   ix->data.literal.value.int_value == 0;
                }
                if (!literal_zero) {
                    char path[256];
                    path[0] = '\0';
                    (void)mc_build_access_path(access, path, sizeof(path));
                    fprintf(stderr,
                            "[AETHELIUM] SD-3b indexed access '%s' (line %d): the element "
                            "address could not be computed, so the index is dropped and the "
                            "base address is used instead. Reported in "
                            "Aethelium/docs/COMPILER-SILENT-DEFECTS.md\n",
                            path[0] ? path : "[index]", access->line);
                }
                ok = mc_emit_expr(ctx, obj);
            } else {
                /* SD-3 -- "never silently use offset 0".
                 *
                 * The fallback below used to be taken unconditionally, so a field
                 * access whose base was a plain integer (`raw: UInt64; raw\b`) was
                 * compiled as `[rax + 0x0]` with no diagnostic at all: a whole ICC
                 * bus (PulseChoreographer.ae's three accessors) was disabled by it.
                 *
                 * The base of `X\field` must be a pointer to a struct, or a struct
                 * value.  An integer/scalar base is a hard error, never offset 0.
                 * A pointer whose element type is a scalar is the same mistake
                 * written with a cast, so it is refused too.
                 *
                 * When the base IS a struct (or a pointer to one) and only the
                 * MEMBER is unknown, the offset-0 fallback still runs, but it now
                 * names itself on stderr: it is loud, it is listed in
                 * docs/COMPILER-SILENT-DEFECTS.md as an open hit, and it is the one
                 * case that could not be made fatal this round without breaking the
                 * consumer build (VFS.ae's `out\rest` -- see the report). */
                const char *base_type = mc_static_type_name(ctx, obj);
                if (base_type) {
                    const char *t = mc_trim_type_prefixes(base_type);
                    const char *pointee = NULL;
                    int is_ptr = 0;
                    int is_struct_value = 0;
                    char elem[256];
                    size_t len = 0;
                    const char *end;
                    if (strncmp(t, "cast<", 5) == 0) t += 5;
                    if (strncmp(t, "ptr<", 4) == 0) { is_ptr = 1; pointee = t + 4; }
                    else if (strncmp(t, "view<", 5) == 0) { is_ptr = 1; pointee = t + 5; }
                    else if (strncmp(t, "[*]", 3) == 0) { is_ptr = 1; pointee = t + 3; }
                    else if (t[0] == '*') { is_ptr = 1; pointee = t + 1; }
                    else if (mc_find_struct(ctx, t)) { is_struct_value = 1; }

                    if (is_ptr && pointee) {
                        end = strrchr(pointee, '>');
                        len = (end && end > pointee) ? (size_t)(end - pointee) : strlen(pointee);
                        if (len == 0 || len >= sizeof(elem)) len = 0;
                        else {
                            memcpy(elem, pointee, len);
                            elem[len] = '\0';
                            if (!mc_find_struct(ctx, mc_trim_type_prefixes(elem))) {
                                is_struct_value = 0;
                            } else {
                                is_struct_value = 1;   /* ptr<declared struct> */
                            }
                        }
                    }

                    if (!is_ptr && !is_struct_value) {
                        mc_error(ctx, access,
                                 "Field access '%s' requires a pointer-to-struct or struct base, "
                                 "but the base has scalar type '%s' (SD-3: an integer base is "
                                 "not a struct pointer; cast it explicitly, e.g. `x as ptr<S>`)",
                                 access->data.access.member, t);
                        return -1;
                    }
                    if (is_ptr && !is_struct_value && len > 0) {
                        mc_error(ctx, access,
                                 "Field access '%s' on a pointer whose element type '%s' is not a "
                                 "declared struct (SD-3)",
                                 access->data.access.member, elem);
                        return -1;
                    }
                }

                /* Layout/member not resolvable: loud, complete, and still offset 0.
                 * Never silent. */
                {
                    char path[256];
                    char cands[320];
                    size_t used = 0;
                    size_t mlen = access->data.access.member ? strlen(access->data.access.member) : 0;
                    size_t fi;
                    path[0] = '\0';
                    cands[0] = '\0';
                    (void)mc_build_access_path(access, path, sizeof(path));
                    if (st && mlen > 0) {
                        /* Name the fields that begin with the requested name and a
                         * '/'.  AetheOS's `out\rest` intends `out\rest/len`; without
                         * this hint the diagnostic reads like a layout problem when
                         * it is really a partial field name. */
                        for (fi = 0; fi < st->field_count; fi++) {
                            const char *fn = st->fields[fi].name;
                            int n;
                            if (!fn || strncmp(fn, access->data.access.member, mlen) != 0) continue;
                            if (fn[mlen] != '/') continue;
                            n = snprintf(cands + used, sizeof(cands) - used, "%s'%s'",
                                         used ? ", " : " candidates: ", fn);
                            if (n < 0 || (size_t)n >= sizeof(cands) - used) break;
                            used += (size_t)n;
                        }
                        /* CR-10: the struct IS known here, so "there is no such member"
                         * is a fact, not a guess -- a hard error, not offset 0.  The
                         * `st == NULL` branch below stays loud-but-non-fatal: there the
                         * layout is unknown (external UEFI protocol interfaces), so the
                         * verifier cannot prove the member is absent.  The four product
                         * configs currently trip neither branch. */
                        if (ctx) ctx->type_name_error = 1;
                        mc_error(ctx, access,
                                 "field '%s' is not a member of struct '%s'%s. A store to a "
                                 "non-existent member used to land at offset 0 and a dropped "
                                 "store used to ship with rc=0 (CR-10), so this is a hard error",
                                 path[0] ? path : access->data.access.member,
                                 st->name ? st->name : "?",
                                 cands);
                        return -1;
                    } else {
                        fprintf(stderr,
                                "[AETHELIUM] SD-3 unresolved field access '%s' (line %d, base type "
                                "'%s'): the field layout is not known in this unit; emitting "
                                "offset 0. This is a silent-wrong-code hazard; reported in "
                                "Aethelium/docs/COMPILER-SILENT-DEFECTS.md\n",
                                path[0] ? path : access->data.access.member,
                                access->line,
                                base_type ? base_type : "<unknown>");
                    }
                }
                ok = mc_emit_expr(ctx, obj);
            }
        }
        if (ok == 0) {
            if (field_type_out) *field_type_out = "UInt64";
            if (field_size_out) *field_size_out = 8;
            return 0; /* 成功保护基地址在 RAX 中，不退化为 0 */
        }
        return -1;
    }

    /* 4. 发射相对偏移的加法指令 (RAX = RAX + field->offset) */
    if (field->offset != 0) {
        if (ctx->machine_bits == 16) {
            if (mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
            if (mc_emit_u16(&ctx->code, (uint16_t)field->offset) != 0) return -1;
        } else if (ctx->machine_bits == 32) {
            if (mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
            if (mc_emit_u32(&ctx->code, field->offset) != 0) return -1;
        } else {
            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
            if (mc_emit_u32(&ctx->code, field->offset) != 0) return -1;
        }
    }

    if (field_type_out) *field_type_out = field->type_name;
    if (field_size_out) *field_size_out = field->size;
    return 0;
}

static int mc_symbol_pointer_base_to_rax(McCtx *ctx, const McSymbol *sym) {
    if (!ctx || !sym) return -1;
    if (sym->kind == MC_SYM_PARAM) return mc_emit_mov_acc_arg(ctx, sym->param_index);
    if (sym->kind == MC_SYM_STACK) return mc_emit_load_acc_from_stack(ctx, sym->stack_offset);
    if (sym->kind == MC_SYM_REG_ALIAS) return mc_emit_mov_acc_from_reg_id(ctx, sym->reg_id);
    if (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM) return mc_emit_global_addr(ctx, sym, 0);
    return -1;
}

static int mc_symbol_base_addr_to_rax(McCtx *ctx, const McSymbol *sym) {
    if (!ctx || !sym) return -1;
    if (sym->kind == MC_SYM_PARAM) return mc_emit_mov_acc_arg(ctx, sym->param_index);
    if (sym->kind == MC_SYM_STACK) {
        if (mc_is_aarch64(ctx)) {
            return mc_emit_a64_stack_addr(ctx, 0, sym->stack_offset);
        }
        if (ctx->machine_bits == 16) {
            /* 16位: lea ax, [bp + disp] -> 8D 46/86 */
            if (mc_emit_u8(&ctx->code, 0x8D) != 0) return -1;
            if (sym->stack_offset >= -128 && sym->stack_offset <= 127) {
                if (mc_emit_u8(&ctx->code, 0x46) != 0) return -1;
                return mc_emit_u8(&ctx->code, (uint8_t)sym->stack_offset);
            } else {
                if (mc_emit_u8(&ctx->code, 0x86) != 0) return -1;
                return mc_emit_u16(&ctx->code, (uint16_t)sym->stack_offset);
            }
        } else if (ctx->machine_bits == 32) {
            if (mc_emit_u8(&ctx->code, 0x8D) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
            return mc_emit_u32(&ctx->code, (uint32_t)sym->stack_offset);
        } else {
            /* 64位 */
            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x8D) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
            return mc_emit_u32(&ctx->code, (uint32_t)sym->stack_offset);
        }
    }
    if (sym->kind == MC_SYM_REG_ALIAS) return mc_emit_mov_acc_from_reg_id(ctx, sym->reg_id);
    if (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM) return mc_emit_global_addr(ctx, sym, 0);
    return -1;
}

static int mc_symbol_type_is_ptr_like(const McSymbol *sym) {
    const char *type_name;
    if (!sym || !sym->type_name) return 0;
    type_name = mc_trim_type_prefixes(sym->type_name);
    /* 兼容 cast<ptr<T>> / ptr<T>(x) 形式残留的类型名 */
    if (strncmp(type_name, "cast<", 5) == 0) type_name += 5;
    return (strncmp(type_name, "ptr<", 4) == 0 ||
            strncmp(type_name, "view<", 5) == 0 ||
            strncmp(type_name, "[*]", 3) == 0 ||
            type_name[0] == '*');
}

/* A struct field whose declared type is a pointer must be dereferenced before
 * it can be indexed: `b\data[i]` is `b->data[i]`, not `(&b->data)[i]`.  The
 * indexed-address path used to skip that load and indexed the struct base. */
static int mc_type_name_is_ptr_like(const char *type_name) {
    if (!type_name) return 0;
    type_name = mc_trim_type_prefixes(type_name);
    if (strncmp(type_name, "cast<", 5) == 0) type_name += 5;
    return (strncmp(type_name, "ptr<", 4) == 0 ||
            strncmp(type_name, "view<", 5) == 0 ||
            type_name[0] == '*');
}

static int mc_resolve_access_layout(McCtx *ctx, ASTNode *access, McSymbol **obj_sym, McStructField **field_out) {
    ASTNode *obj;
    const char *member;
    McSymbol *sym;
    const char *struct_name = NULL;
    const char *sym_type_name = NULL;
    McStructInfo *st;
    McStructField *field;
    if (!ctx || !access || access->type != AST_ACCESS || !obj_sym || !field_out) return -1;
    obj = access->data.access.object;
    member = access->data.access.member;
    if (!obj || obj->type != AST_IDENT || !member) return -1;
    sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj->data.ident.name);
    if (!sym) {
        sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, obj->data.ident.name);
    }
    if (!sym || !sym->type_name) return -1;
    sym_type_name = mc_trim_type_prefixes(sym->type_name);
    struct_name = mc_extract_struct_name_from_type(sym_type_name, "ptr<");
    if (!struct_name) struct_name = mc_extract_struct_name_from_type(sym_type_name, "view<");
    if (!struct_name && sym_type_name[0] == '*') struct_name = sym_type_name + 1;
    if (!struct_name && strncmp(sym_type_name, "[*]", 3) == 0) struct_name = sym_type_name + 3;
    if (!struct_name && mc_find_struct(ctx, sym_type_name)) struct_name = sym_type_name;
    if (!struct_name) return -1;
    st = mc_find_struct(ctx, struct_name);
    if (!st) return -1;
    field = mc_find_struct_field(st, member);
    if (!field) return -1;
    *obj_sym = sym;
    *field_out = field;
    return 0;
}

/* ============================================================================
 * CR-6: `cast<X>` / `ptr<X>` / `view<X>` spelling -> the type it denotes.
 *
 * WHY THIS EXISTS.  A cast can be spelled three ways, and the *element size* of an
 * indexed access must not depend on which one the author picked:
 *
 *     cast<ptr<UInt16>>(p)[i]      the cast target is `ptr<UInt16>`
 *     ptr<UInt16>(p)[i]            the same cast, call-shaped
 *     (p as ptr<UInt16>)[i]        the `as` form
 *
 * They did differ.  `mc_access_index_elem_size` pulled the text between the first
 * `<` and the LAST `>` (`strrchr`) and handed it to `mc_ptr_elem_size_from_type`:
 *
 *     "ptr<UInt16>"       -> inner text "UInt16"  -> not a pointer form -> 1
 *     "cast<ptr<UInt16>>" -> inner text "ptr<UInt16" (the outer `>` is eaten)
 *
 * so the call-shaped and the nested spellings silently indexed by ONE byte and
 * loaded one byte (`movzx eax,byte [rax]`) whatever `T` was -- for `UInt16/32/64`
 * that reads the wrong bytes at the wrong addresses.  The `as` form was right
 * because it carries the complete `ptr<UInt16>` type name.
 *
 * `mc_unwrap_type_text` strips ONE leading `cast<...>` wrapper (the outer `>` is
 * the final character of the name, so the inner text is the whole span between),
 * and `mc_matching_gt` finds the bracket that closes the one we are inside of --
 * so `ptr<ptr<T>>` and `ptr<D/S>` no longer truncate at the wrong `>`.
 * ========================================================================== */
static const char *mc_unwrap_type_text(const char *type_name, char *out, size_t out_sz) {
    const char *t = mc_trim_type_prefixes(type_name);
    size_t len, inner;
    if (!t || !out || out_sz == 0) return NULL;
    if (strncmp(t, "cast<", 5) == 0) {
        len = strlen(t);
        if (len < 7 || t[len - 1] != '>') return NULL;   /* malformed wrapper */
        inner = len - 6;                                 /* drop `cast<` and one `>` */
        if (inner == 0 || inner >= out_sz) return NULL;
        memcpy(out, t + 5, inner);
        out[inner] = '\0';
        return out;
    }
    if (strlen(t) >= out_sz) return NULL;
    strcpy(out, t);
    return out;
}

/* Index of the `>` that closes the `<` immediately before `start` (depth aware),
 * or NULL when the brackets never balance. */
static const char *mc_matching_gt(const char *start) {
    int depth = 1;
    if (!start) return NULL;
    while (*start) {
        if (*start == '<') depth++;
        else if (*start == '>') {
            depth--;
            if (depth == 0) return start;
        }
        start++;
    }
    return NULL;
}

/* Element size of whatever `type_name` denotes when it is indexed/stepped:
 * `ptr<T>`, `view<T>`, `[*]T`, `*T` and `[N]T` all step by sizeof(T).  Returns 0
 * when the text is not one of those forms, so every caller can apply its own
 * fallback instead of silently taking a made-up width. */
static uint32_t mc_ptr_elem_size_from_type(McCtx *ctx, const char *type_name) {
    const char *start;
    const char *end;
    char elem[128];
    char unwrapped[256];
    if (!type_name) return 0;
    type_name = mc_unwrap_type_text(type_name, unwrapped, sizeof(unwrapped));
    if (!type_name) return 0;
    if (strncmp(type_name, "ptr<", 4) == 0) {
        start = type_name + 4;
        end = mc_matching_gt(start);
        if (!end || end <= start) return 0;
        if ((size_t)(end - start) >= sizeof(elem)) return 0;
        memcpy(elem, start, (size_t)(end - start));
        elem[end - start] = '\0';
    } else if (strncmp(type_name, "view<", 5) == 0) {
        start = type_name + 5;
        end = mc_matching_gt(start);
        if (!end || end <= start) return 0;
        if ((size_t)(end - start) >= sizeof(elem)) return 0;
        memcpy(elem, start, (size_t)(end - start));
        elem[end - start] = '\0';
    } else if (strncmp(type_name, "[*]", 3) == 0) {
        start = type_name + 3;
        if (!*start) return 0;
        if (strlen(start) >= sizeof(elem)) return 0;
        strcpy(elem, start);
    } else if (type_name[0] == '*') {
        start = type_name + 1;
        if (!*start) return 0;
        if (strlen(start) >= sizeof(elem)) return 0;
        strcpy(elem, start);
    } else if (type_name[0] == '[') {
        /* Fix for array type size extraction: `[N]T` steps by sizeof(T). */
        const char *rbracket = strchr(type_name, ']');
        if (rbracket && rbracket[1]) {
            return mc_type_size_from_name(ctx, rbracket + 1);
        }
        return 0;
    } else {
        return 0;
    }
    return mc_type_size_from_name(ctx, elem);
}

static uint32_t mc_array_elem_size_from_type_name(McCtx *ctx, const char *type_name, uint32_t fallback_size) {
    const char *rbracket;
    if (!type_name) return fallback_size ? fallback_size : 1;
    type_name = mc_trim_type_prefixes(type_name);
    if (type_name[0] != '[') return fallback_size ? fallback_size : 1;
    rbracket = strchr(type_name, ']');
    if (!rbracket || !rbracket[1]) return fallback_size ? fallback_size : 1;
    return mc_type_size_from_name(ctx, rbracket + 1);
}

static uint32_t mc_local_slot_size(McCtx *ctx, const char *type_name) {
    uint32_t size = 8;
    if (type_name && *type_name) {
        uint32_t actual = mc_type_size_from_name(ctx, type_name);
        /* CR-1: an *array* type that could not be parsed must not be rounded up to
         * the 8-byte "unknown type" default -- that is exactly how `[0x3C0]UInt8`
         * became one byte.  Return 0 so every storage site is forced to fail. */
        if (actual == 0 && mc_trim_type_prefixes(type_name)[0] == '[') return 0;
        if (actual > size) size = actual;
    }
    if ((size & 7u) != 0) {
        size = (size + 7u) & ~7u;
    }
    return size;
}

/* ============================================================================
 * CR-8: `x[i]` is only meaningful when `x` is an array or a pointer.
 *
 * `g/ml/ctx/va[index]` on `var g/ml/ctx/va: UInt64` used to compile.  The object
 * fell through every array/pointer case, `mc_access_index_elem_size` answered 1,
 * and `mc_emit_indexed_address` emitted
 *
 *     lea rax,[&g/ml/ctx/va] ; add rax,index ; movzx eax,byte [rax]
 *
 * -- a BYTE-ARRAY read of a 64-bit scalar.  Measured in the product: the correct
 * Context virtual address `0x1005204000` came back as `byte[5] == 0`, so a Ring-3
 * service was handed a Context pointer of 0 and never attached.  rc=0, no
 * diagnostic.  Same family as CR-1 (`[0x3C0]` read as 1 byte) and CR-6
 * (`ptr<T>(p)[i]` stepped one byte): a data access whose width/stride is silently
 * derived from something other than the declared type.
 *
 * The rule: when the indexed object's type is *known* and is neither an array
 * (`[N]T`) nor a pointer (`ptr<T>` / `view<T>` / `[*]T` / `*T`), indexing it is a
 * hard error naming the object, its type and the line.  When the type cannot be
 * resolved (a call result, an under-annotated inference) the historical fallback
 * is kept: the compiler must not invent a verdict it has no facts for, and
 * rejecting every un-inferable name would break merely under-annotated code.
 * ========================================================================== */
static int mc_type_is_known_non_indexable(McCtx *ctx, const char *type_name) {
    const char *t = mc_trim_type_prefixes(type_name);
    if (!t || !*t) return 0;
    if (t[0] == '[') return 0;                             /* [N]T / [*]T */
    if (mc_ptr_elem_size_from_type(ctx, t) > 0) return 0;   /* ptr<T>/view<T>/*T */
    if (strcmp(t, "UInt8") == 0 || strcmp(t, "Int8") == 0 ||
        strcmp(t, "u8") == 0 || strcmp(t, "i8") == 0 ||
        strcmp(t, "Bool") == 0 || strcmp(t, "bool") == 0 ||
        strcmp(t, "UInt16") == 0 || strcmp(t, "Int16") == 0 ||
        strcmp(t, "u16") == 0 || strcmp(t, "i16") == 0 ||
        strcmp(t, "UInt32") == 0 || strcmp(t, "Int32") == 0 ||
        strcmp(t, "u32") == 0 || strcmp(t, "i32") == 0 ||
        strcmp(t, "UInt64") == 0 || strcmp(t, "Int64") == 0 ||
        strcmp(t, "u64") == 0 || strcmp(t, "i64") == 0 ||
        strcmp(t, "PhysAddr") == 0 || strcmp(t, "VirtAddr") == 0) return 1;
    if (strncmp(t, "reg<", 4) == 0 || strncmp(t, "port<", 5) == 0) return 1;
    if (ctx && mc_find_struct(ctx, t)) return 1;            /* a struct VALUE */
    return 0;                                               /* unknown: no verdict */
}

static void mc_index_type_error(McCtx *ctx, const ASTNode *access,
                                const char *obj_name, const char *type_name) {
    if (ctx) ctx->type_name_error = 1;   /* sticky: the emitter refuses the artifact */
    mc_error(ctx, access,
             "cannot index '%s': type '%s' is neither an array ([N]T) nor a pointer "
             "(ptr<T> / view<T> / [*]T).  Indexing a scalar used to compile and "
             "silently read `&scalar + index` one byte at a time -- cast the address "
             "explicitly, e.g. `cast<ptr<UInt8>>(x)[i]` or `(x as ptr<UInt8>)[i]`",
             (obj_name && *obj_name) ? obj_name : "<expression>",
             (type_name && *type_name) ? type_name : "<unknown>");
}

static uint32_t mc_access_index_elem_size(McCtx *ctx, ASTNode *access) {
    ASTNode *obj;
    if (!ctx || !access || access->type != AST_ACCESS) return 1;
    obj = access->data.access.object;
    if (!obj) return 1;
    if (obj->type == AST_CALL &&
        obj->data.call.func &&
        obj->data.call.func->type == AST_IDENT &&
        obj->data.call.func->data.ident.name) {
        const char *callee = obj->data.call.func->data.ident.name;
        if (strncmp(callee, "cast<", 5) == 0 || strncmp(callee, "ptr<", 4) == 0 ||
            strncmp(callee, "view<", 5) == 0) {
            /* CR-6: the *type* this call denotes, not a substring of its name.
             *   `cast<ptr<UInt16>>` -> `ptr<UInt16>` -> element UInt16 (2 bytes)
             *   `ptr<UInt16>`       -> `ptr<UInt16>` -> element UInt16 (2 bytes)
             * Before CR-6 both produced the text "UInt16"/"ptr<UInt16" -- neither
             * is a pointer form -- so the element size fell back to 1 and every
             * `[i]` stepped a single byte with a one-byte load. */
            char type_buf[192];
            const char *type_text = mc_unwrap_type_text(callee, type_buf, sizeof(type_buf));
            uint32_t elem = type_text ? mc_ptr_elem_size_from_type(ctx, type_text) : 0;
            if (elem > 0) return elem;
            /* CR-8: a cast to a *known* non-pointer type is indexed by nobody:
             * `cast<UInt64>(x)[i]` must be a diagnostic, not a byte read. */
            if (type_text && mc_type_is_known_non_indexable(ctx, type_text)) {
                mc_index_type_error(ctx, access, callee, type_text);
            }
            return 1;
        }
        return (uint32_t)mc_word_bytes(ctx);
    }
    if (obj->type == AST_TYPECAST &&
        obj->data.typecast.target_type &&
        obj->data.typecast.target_type->type == AST_TYPE) {
        const char *target = obj->data.typecast.target_type->data.type.name;
        uint32_t elem_size = mc_ptr_elem_size_from_type(ctx, target);
        if (elem_size == 0 && mc_type_is_known_non_indexable(ctx, target)) {
            mc_index_type_error(ctx, access, target, target);
            return 1;
        }
        return elem_size ? elem_size : (uint32_t)mc_word_bytes(ctx);
    }
    if (obj->type == AST_IDENT) {
        McSymbol *sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj->data.ident.name);
        if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, obj->data.ident.name);
        if (sym) {
            uint32_t elem_size = mc_ptr_elem_size_from_type(ctx, sym->type_name);
            if (elem_size == 0 && mc_type_is_known_non_indexable(ctx, sym->type_name)) {
                /* CR-8: `g/ml/ctx/va[index]` on a UInt64 global. */
                mc_index_type_error(ctx, access, obj->data.ident.name, sym->type_name);
            }
            return elem_size ? elem_size : 1;
        }
    } else if (obj->type == AST_ACCESS) {
        McSymbol *obj_sym = NULL;
        McStructField *field = NULL;
        if (mc_resolve_access_layout(ctx, obj, &obj_sym, &field) == 0 && field) {
            uint32_t elem_size = mc_ptr_elem_size_from_type(ctx, field->type_name);
            if (elem_size == 0 && mc_type_is_known_non_indexable(ctx, field->type_name)) {
                mc_index_type_error(ctx, access, field->name, field->type_name);
            }
            return elem_size ? elem_size : 1;
        }
    }

    /* SD-11: the object may be a computed lvalue (`(p as ptr<S>)\arr[i]`) whose
     * symbol-based layout mc_resolve_access_layout cannot bind, even though its
     * ELEMENT TYPE is fully derivable from the type system.  Falling through to
     * `1` would silently scale the index wrongly for any element wider than a
     * byte (`[8]UInt64` -> 8), so resolve it from the runtime type instead. */
    {
        const char *elem_type = mc_access_runtime_type_name(ctx, access);
        if (elem_type) {
            uint32_t size = mc_type_size_from_name(ctx, elem_type);
            if (size > 0) return size;
        }
    }
    return 1;
}

static int mc_emit_indexed_address(McCtx *ctx, ASTNode *access) {
    ASTNode *obj;
    McSymbol *sym = NULL;
    McSymbol *obj_sym = NULL;
    McStructField *field = NULL;
    uint32_t elem_size;
    int is_pbit_block = 0;
    if (!ctx || !access || access->type != AST_ACCESS || !access->data.access.index_expr) return -1;
    obj = access->data.access.object;
    if (!obj) return -1;

    if (obj->type == AST_IDENT) {
        McSymbol *psym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj->data.ident.name);
        if (psym && psym->type_name && strcmp(psym->type_name, "pbit_block") == 0) {
            is_pbit_block = 1;
        }
    }

    /* 1. 硬件级 pbit_block 切片安全边界校验与基址计算 */
    if (is_pbit_block && !mc_is_aarch64(ctx)) {
        McSymbol *psym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj->data.ident.name);
        if (mc_emit_expr(ctx, access->data.access.index_expr) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* push rax (index) */
        if (mc_emit_load_acc_from_stack(ctx, psym->stack_offset + 16) != 0) return -1; /* rax = size */
        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; /* pop rcx (index) */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x39) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; /* cmp rcx, rax */
        if (mc_emit_u8(&ctx->code, 0x72) != 0 || mc_emit_u8(&ctx->code, 0x02) != 0) return -1; /* jb +2 */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x0B) != 0) return -1; /* ud2 */
        
        if (mc_emit_u8(&ctx->code, 0x51) != 0) return -1; /* push rcx */
        if (mc_emit_load_acc_from_stack(ctx, psym->stack_offset) != 0) return -1; /* rax = start */
        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; /* pop rcx */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; /* add rax, rcx */
        return 0;
    }

    (void)is_pbit_block; /* 消除 -Wunused-variable 警告 */

    /* 2. 普通标识符与未注册外部全局数组 (如 g/gdt) 的基址计算 */
    if (obj->type == AST_IDENT && obj->data.ident.name) {
        sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj->data.ident.name);
        if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, obj->data.ident.name);
        if (!sym) {
            /* CR-10: `g/undeclared[i] = v` used to invent an extern symbol plus a PC32
             * relocation ("支持未显式注册的全局数组 (如 g/gdt)").  Nothing ever defines
             * that symbol, so the displacement stayed 0 -- and `.hda`/`.srv` carry no
             * relocation zone at all, so the store landed on a code address while the
             * build reported success.  Measured: `g/cr10/nope[i] = 1` compiled rc=0
             * into `lea rax,[rel 0]` + a store 0x11E bytes into the ActFlow.
             *
             * A real cross-unit global is written `extern var g/x: [N]T` (AELibrary's
             * `g/mirror/state`); that declaration IS in the symbol table, so it does
             * not reach this branch.  The only thing refused here is a name that
             * nothing declares. */
            char hint[320];
            mc_lvalue_separator_hint(ctx, obj->data.ident.name, NULL, hint, sizeof(hint));
            mc_lvalue_error(ctx, access, obj->data.ident.name, NULL,
                            "no local, global or `extern` declaration of that name exists here, "
                            "so this indexed access cannot be addressed", hint);
            return -1;
        } else {
            if (mc_symbol_type_is_ptr_like(sym)) {
                if (mc_symbol_pointer_base_to_rax(ctx, sym) != 0) return -1;
            } else {
                if (mc_symbol_base_addr_to_rax(ctx, sym) != 0) return -1;
            }
        }
    } else if (obj->type == AST_ACCESS) {
        if (mc_resolve_access_layout(ctx, obj, &obj_sym, &field) != 0 || !obj_sym || !field) {
            /* =============================================================
             * SD-11 -- an address, never a value.
             *
             * `(p as ptr<S>)\arr[i]`: the object is a field of a CAST expression,
             * so it has no symbol for mc_resolve_access_layout to bind and the
             * symbol-based path below cannot run.  The old code simply gave up
             * (`return -1`); the caller then fell back to
             * `mc_emit_expr(object)`, which materialises the field's **content**
             * (a load) where the caller asked for its **address**.  AEFS hit
             * exactly this and took a #GP.
             *
             * The unindexed form `&(p as ptr<S>)\arr` already computes the right
             * address through mc_emit_address_of_access, so reuse it here: RAX =
             * address of the object, and the shared index scaling below adds
             * `i * element_size`.  Nothing new is invented -- this only makes the
             * indexed form agree with the unindexed one.
             * ============================================================= */
            const char *obj_type_name = NULL;
            uint32_t obj_type_size = 0;
            if (mc_is_aarch64(ctx)) {
                /* The fallback below is x86-coded; there is no AArch64 layout
                 * for this shape, so refuse instead of emitting x86 bytes. */
                mc_error(ctx, obj,
                         "Cannot compute element address: the indexed object's field "
                         "layout is not resolvable on AArch64");
                return -1;
            }
            if (mc_emit_address_of_access(ctx, obj, &obj_type_name, &obj_type_size) != 0) {
                return -1;
            }
            if (mc_type_name_is_ptr_like(obj_type_name)) {
                if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
            }
            goto index_scaling;
        }
        if (mc_symbol_type_is_ptr_like(obj_sym)) {
            if (mc_symbol_pointer_base_to_rax(ctx, obj_sym) != 0) return -1;
        } else {
            if (mc_symbol_base_addr_to_rax(ctx, obj_sym) != 0) return -1;
        }
        if (field->offset != 0) {
            if (ctx->machine_bits == 16) {
                if (mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
                if (mc_emit_u16(&ctx->code, (uint16_t)field->offset) != 0) return -1;
            } else if (ctx->machine_bits == 32) {
                if (mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
                if (mc_emit_u32(&ctx->code, field->offset) != 0) return -1;
            } else {
                if (mc_is_aarch64(ctx)) {
                    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(0, 0, (uint16_t)field->offset)) != 0) return -1;
                } else {
                    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
                    if (mc_emit_u32(&ctx->code, field->offset) != 0) return -1;
                }
            }
        }
        /* RAX now holds &field.  A pointer-typed field holds the element base. */
        if (mc_type_name_is_ptr_like(field->type_name)) {
            if (mc_is_aarch64(ctx)) {
                if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(0, 0, 0, 8)) != 0) return -1;
            } else {
                if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
            }
        }
    } else if (obj->type == AST_TYPECAST) {
        if (mc_emit_expr(ctx, obj) != 0) return -1;
    } else {
        if (mc_emit_expr(ctx, obj) != 0) return -1;
    }

    /* 3. 压入基物理地址并计算索引偏移 (Multi-architecture) */
index_scaling:
    if (mc_is_aarch64(ctx)) {
        if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
    } else {
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
    }

    if (mc_emit_expr(ctx, access->data.access.index_expr) != 0) return -1;
    elem_size = mc_access_index_elem_size(ctx, access);

    if (elem_size > 1) {
        if (mc_is_aarch64(ctx)) {
            if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
            if (mc_emit_mov_acc_imm(ctx, (int64_t)elem_size) != 0) return -1;
            if (mc_emit_a64_pop_reg(ctx, 1) != 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_mul(0, 1, 0)) != 0) return -1;
        } else {
            if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
            if (mc_emit_mov_acc_imm(ctx, (int64_t)elem_size) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;
            if (ctx->machine_bits == 16) {
                if (mc_emit_u8(&ctx->code, 0xF7) != 0 || mc_emit_u8(&ctx->code, 0xE9) != 0) return -1;
            } else if (ctx->machine_bits == 32) {
                if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xAF) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
            } else {
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xAF) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
            }
        }
    }

    if (mc_is_aarch64(ctx)) {
        if (mc_emit_a64_pop_reg(ctx, 1) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_reg(0, 1, 0)) != 0) return -1;
    } else {
        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;
        if (ctx->machine_bits == 16) {
            if (mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
        } else if (ctx->machine_bits == 32) {
            if (mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
        } else {
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
        }
    }
    return 0;
}

static int mc_emit_hw_state_snapshot(McCtx *ctx, ASTNode *target_ptr_expr) {
    McStructInfo *st;
    McStructField *f_rax, *f_rbx, *f_rcx, *f_rdx, *f_rsi, *f_rdi, *f_rbp;
    McStructField *f_r8, *f_r9, *f_r10, *f_r11, *f_r12, *f_r13, *f_r14, *f_r15;
    McStructField *f_rsp, *f_rip, *f_pt;
    if (!ctx || !target_ptr_expr) return -1;
    st = mc_find_struct(ctx, "ThreadContext");
    if (!st) return -1;
    f_rax = mc_find_struct_field(st, "rax");
    f_rbx = mc_find_struct_field(st, "rbx");
    f_rcx = mc_find_struct_field(st, "rcx");
    f_rdx = mc_find_struct_field(st, "rdx");
    f_rsi = mc_find_struct_field(st, "rsi");
    f_rdi = mc_find_struct_field(st, "rdi");
    f_rbp = mc_find_struct_field(st, "rbp");
    f_r8 = mc_find_struct_field(st, "r8");
    f_r9 = mc_find_struct_field(st, "r9");
    f_r10 = mc_find_struct_field(st, "r10");
    f_r11 = mc_find_struct_field(st, "r11");
    f_r12 = mc_find_struct_field(st, "r12");
    f_r13 = mc_find_struct_field(st, "r13");
    f_r14 = mc_find_struct_field(st, "r14");
    f_r15 = mc_find_struct_field(st, "r15");
    f_rsp = mc_find_struct_field(st, "rsp");
    f_rip = mc_find_struct_field(st, "rip");
    f_pt = mc_find_struct_field(st, "page/table");
    if (!f_rax) {
        return -1;
    }

    if (mc_emit_expr(ctx, target_ptr_expr) != 0) return -1; /* RAX = target context pointer */
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov r10, rax */

    if (mc_emit_store_reg_to_base_disp(ctx, 10, 0, (int32_t)f_rax->offset) != 0) return -1;
    if (f_rbx && mc_emit_store_reg_to_base_disp(ctx, 10, 3, (int32_t)f_rbx->offset) != 0) return -1;
    if (f_rcx && mc_emit_store_reg_to_base_disp(ctx, 10, 1, (int32_t)f_rcx->offset) != 0) return -1;
    if (f_rdx && mc_emit_store_reg_to_base_disp(ctx, 10, 2, (int32_t)f_rdx->offset) != 0) return -1;
    if (f_rsi && mc_emit_store_reg_to_base_disp(ctx, 10, 6, (int32_t)f_rsi->offset) != 0) return -1;
    if (f_rdi && mc_emit_store_reg_to_base_disp(ctx, 10, 7, (int32_t)f_rdi->offset) != 0) return -1;
    if (f_rbp && mc_emit_store_reg_to_base_disp(ctx, 10, 5, (int32_t)f_rbp->offset) != 0) return -1;
    if (f_r8 && mc_emit_store_reg_to_base_disp(ctx, 10, 8, (int32_t)f_r8->offset) != 0) return -1;
    if (f_r9 && mc_emit_store_reg_to_base_disp(ctx, 10, 9, (int32_t)f_r9->offset) != 0) return -1;
    if (f_r10 && mc_emit_store_reg_to_base_disp(ctx, 10, 10, (int32_t)f_r10->offset) != 0) return -1;
    if (f_r11 && mc_emit_store_reg_to_base_disp(ctx, 10, 11, (int32_t)f_r11->offset) != 0) return -1;
    if (f_r12 && mc_emit_store_reg_to_base_disp(ctx, 10, 12, (int32_t)f_r12->offset) != 0) return -1;
    if (f_r13 && mc_emit_store_reg_to_base_disp(ctx, 10, 13, (int32_t)f_r13->offset) != 0) return -1;
    if (f_r14 && mc_emit_store_reg_to_base_disp(ctx, 10, 14, (int32_t)f_r14->offset) != 0) return -1;
    if (f_r15 && mc_emit_store_reg_to_base_disp(ctx, 10, 15, (int32_t)f_r15->offset) != 0) return -1;
    if (f_rsp && mc_emit_store_reg_to_base_disp(ctx, 10, 4, (int32_t)f_rsp->offset) != 0) return -1;

    /* RIP snapshot: call $+5 ; pop rcx */
    if (f_rip) {
        if (mc_emit_u8(&ctx->code, 0xE8) != 0 || mc_emit_u32(&ctx->code, 0) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;
        if (mc_emit_store_reg_to_base_disp(ctx, 10, 1, (int32_t)f_rip->offset) != 0) return -1;
    }

    /* page/table snapshot from CR3 */
    if (f_pt) {
        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0 || mc_emit_u8(&ctx->code, 0xD8) != 0) return -1; /* mov rax, cr3 */
        if (mc_emit_store_reg_to_base_disp(ctx, 10, 0, (int32_t)f_pt->offset) != 0) return -1;
    }
    return 0;
}

static int mc_build_access_path(ASTNode *node, char *buf, size_t buf_sz) {
    size_t used;
    if (!buf || buf_sz == 0 || !node) return -1;
    if (node->type == AST_IDENT && node->data.ident.name) {
        snprintf(buf, buf_sz, "%s", node->data.ident.name);
        return 0;
    }
    if (node->type != AST_ACCESS || !node->data.access.member) return -1;
    if (mc_build_access_path(node->data.access.object, buf, buf_sz) != 0) return -1;
    used = strlen(buf);
    if (used + 1 + strlen(node->data.access.member) + 1 > buf_sz) return -1;
    buf[used++] = '/';
    strcpy(buf + used, node->data.access.member);
    return 0;
}

/* 前向引用哨兵：函数已声明但尚未发射，其代码偏移未知 */
#define MC_FUNC_OFFSET_PENDING ((uint64_t)0xFFFFFFFFFFFFFFFFULL)

static int mc_ctx_find_func(const McCtx *ctx, const char *name, uint64_t *off_out);

static int mc_ctx_add_func(McCtx *ctx, const char *name, uint64_t off, uint64_t size) {
    McFuncSymbol *grown;
    size_t i;
    if (!ctx || !name) return -1;
    /* 去重：同一函数名只保留一条记录（支持发射前预注册 + 发射时回填偏移） */
    for (i = 0; i < ctx->func_count; i++) {
        if (strcmp(ctx->funcs[i].name, name) == 0) {
            ctx->funcs[i].offset = off;
            ctx->funcs[i].size = size;
            return 0;
        }
    }
    if (ctx->func_count >= ctx->func_cap) {
        ctx->func_cap = (ctx->func_cap == 0) ? 32 : ctx->func_cap * 2;
        grown = (McFuncSymbol *)realloc(ctx->funcs, ctx->func_cap * sizeof(McFuncSymbol));
        if (!grown) return -1;
        ctx->funcs = grown;
    }
    ctx->funcs[ctx->func_count].name = strdup(name);
    if (!ctx->funcs[ctx->func_count].name) return -1;
    ctx->funcs[ctx->func_count].offset = off;
    ctx->funcs[ctx->func_count].size = size;
    ctx->func_count++;
    return 0;
}

/*
 * 记录一次“函数地址前向引用”修正：&func / func 作为值时，
 * 若目标函数尚未发射（声明在其后），先发射 lea reg,[rip+0]，
 * 待全部函数发射完成后再回填正确的 32 位 RIP 相对位移。
 */
static int mc_ctx_add_func_addr_fixup(McCtx *ctx, const char *target, size_t disp_off) {
    McFuncAddrFixup *grown;
    if (!ctx || !target) return -1;
    if (ctx->func_addr_fixup_count >= ctx->func_addr_fixup_cap) {
        ctx->func_addr_fixup_cap = (ctx->func_addr_fixup_cap == 0) ? 32 : ctx->func_addr_fixup_cap * 2;
        grown = (McFuncAddrFixup *)realloc(ctx->func_addr_fixups,
                                           ctx->func_addr_fixup_cap * sizeof(McFuncAddrFixup));
        if (!grown) return -1;
        ctx->func_addr_fixups = grown;
    }
    ctx->func_addr_fixups[ctx->func_addr_fixup_count].target_name = strdup(target);
    if (!ctx->func_addr_fixups[ctx->func_addr_fixup_count].target_name) return -1;
    ctx->func_addr_fixups[ctx->func_addr_fixup_count].disp_off = disp_off;
    ctx->func_addr_fixup_count++;
    return 0;
}

/* 发射 lea reg,[rip+disp32]；目标函数已发射时直接写入位移，
 * 未发射（前向引用）时写入 0 并登记修正记录。 */
static int mc_emit_func_addr_lea(McCtx *ctx, const char *name, int dst_reg_low3) {
    uint64_t func_off = 0;
    size_t disp_off;
    uint8_t modrm;
    if (!ctx || !name) return -1;
    if (mc_ctx_find_func(ctx, name, &func_off) != 0) return -1;
    modrm = (uint8_t)(0x05 | ((dst_reg_low3 & 0x7) << 3));
    if (mc_emit_u8(&ctx->code, 0x48) != 0 ||
        mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, modrm) != 0) return -1;
    disp_off = ctx->code.size;
    if (func_off == MC_FUNC_OFFSET_PENDING) {
        if (mc_ctx_add_func_addr_fixup(ctx, name, disp_off) != 0) return -1;
        return mc_emit_u32(&ctx->code, 0);
    }
    {
        int64_t disp = (int64_t)func_off - (int64_t)(disp_off + 4);
        if (disp < INT32_MIN || disp > INT32_MAX) return -1;
        return mc_emit_u32(&ctx->code, (uint32_t)(int32_t)disp);
    }
}

/* 全部函数发射完成后回填前向引用位移 */
static int mc_resolve_func_addr_fixups(McCtx *ctx) {
    size_t i;
    if (!ctx) return -1;
    for (i = 0; i < ctx->func_addr_fixup_count; i++) {
        uint64_t func_off = 0;
        int64_t disp;
        if (mc_ctx_find_func(ctx, ctx->func_addr_fixups[i].target_name, &func_off) != 0 ||
            func_off == MC_FUNC_OFFSET_PENDING) {
            /* 前向引用回填失败 = 该函数从未被发射 = 未定义函数符号。
             * 必须报错并给出符号名（T2.0.3 / Q6），不得静默留 0 位移。 */
            mc_error(ctx, NULL, "Undefined function '%s' referenced by address",
                     ctx->func_addr_fixups[i].target_name);
            return -1;
        }
        disp = (int64_t)func_off - (int64_t)(ctx->func_addr_fixups[i].disp_off + 4);
        if (disp < INT32_MIN || disp > INT32_MAX) return -1;
        mc_patch_u32(&ctx->code, ctx->func_addr_fixups[i].disp_off, (uint32_t)(int32_t)disp);
    }
    return 0;
}

static int mc_ctx_find_func(const McCtx *ctx, const char *name, uint64_t *off_out) {
    size_t i;
    if (!ctx || !name) return -1;
    for (i = 0; i < ctx->func_count; i++) {
        if (strcmp(ctx->funcs[i].name, name) == 0) {
            if (off_out) *off_out = ctx->funcs[i].offset;
            return 0;
        }
    }
    return -1;
}

static int mc_ctx_add_call_fixup(McCtx *ctx, const char *target, size_t rel_off, int rel_width) {
    McCallFixup *grown;
    if (!ctx || !target) return -1;
    if (ctx->call_count >= ctx->call_cap) {
        ctx->call_cap = (ctx->call_cap == 0) ? 64 : ctx->call_cap * 2;
        grown = (McCallFixup *)realloc(ctx->calls, ctx->call_cap * sizeof(McCallFixup));
        if (!grown) return -1;
        ctx->calls = grown;
    }
    ctx->calls[ctx->call_count].target_name = strdup(target);
    if (!ctx->calls[ctx->call_count].target_name) return -1;
    ctx->calls[ctx->call_count].rel_off = rel_off;
    ctx->calls[ctx->call_count].rel_width = rel_width;
    ctx->call_count++;
    return 0;
}

static int mc_new_label(McCtx *ctx) {
    McLabel *grown;
    int id;
    if (!ctx) return -1;
    if (ctx->label_count >= ctx->label_cap) {
        ctx->label_cap = (ctx->label_cap == 0) ? 32 : ctx->label_cap * 2;
        grown = (McLabel *)realloc(ctx->labels, ctx->label_cap * sizeof(McLabel));
        if (!grown) return -1;
        ctx->labels = grown;
    }
    id = (int)ctx->label_count;
    ctx->labels[ctx->label_count].bound = 0;
    ctx->labels[ctx->label_count].pos = 0;
    ctx->label_count++;
    return id;
}

static int mc_bind_label(McCtx *ctx, int label_id) {
    if (!ctx || label_id < 0 || (size_t)label_id >= ctx->label_count) return -1;
    ctx->labels[label_id].bound = 1;
    ctx->labels[label_id].pos = ctx->code.size;
    return 0;
}

static int mc_add_branch_fixup(McCtx *ctx, int label_id, size_t rel_off, int rel_width) {
    McBranchFixup *grown;
    if (!ctx || label_id < 0) return -1;
    if (ctx->branch_count >= ctx->branch_cap) {
        ctx->branch_cap = (ctx->branch_cap == 0) ? 64 : ctx->branch_cap * 2;
        grown = (McBranchFixup *)realloc(ctx->branches, ctx->branch_cap * sizeof(McBranchFixup));
        if (!grown) return -1;
        ctx->branches = grown;
    }
    ctx->branches[ctx->branch_count].label_id = label_id;
    ctx->branches[ctx->branch_count].rel_off = rel_off;
    ctx->branches[ctx->branch_count].rel_width = rel_width;
    ctx->branch_count++;
    return 0;
}

static int mc_emit_a64_bcond_label(McCtx *ctx, int cond, int label_id) {
    size_t off;
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    off = ctx->code.size;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_b_cond(cond, 0)) != 0) return -1;
    return mc_add_branch_fixup(ctx, label_id, off, 18);
}

static int mc_emit_jmp_label(McCtx *ctx, int label_id) {
    size_t off;
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        off = ctx->code.size;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_b(0)) != 0) return -1;
        return mc_add_branch_fixup(ctx, label_id, off, 26);
    }
    if (mc_emit_u8(&ctx->code, 0xE9) != 0) return -1;
    off = ctx->code.size;
    if (ctx->machine_bits == 16) {
        if (mc_emit_u16(&ctx->code, 0) != 0) return -1;
        return mc_add_branch_fixup(ctx, label_id, off, 2);
    }
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
    return mc_add_branch_fixup(ctx, label_id, off, 4);
}

static int mc_emit_jz_label(McCtx *ctx, int label_id) {
    size_t off;
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        off = ctx->code.size;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_cbz(0, 0, 1)) != 0) return -1;
        return mc_add_branch_fixup(ctx, label_id, off, 19);
    }
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x84) != 0) return -1;
    off = ctx->code.size;
    if (ctx->machine_bits == 16) {
        if (mc_emit_u16(&ctx->code, 0) != 0) return -1;
        return mc_add_branch_fixup(ctx, label_id, off, 2);
    }
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
    return mc_add_branch_fixup(ctx, label_id, off, 4);
}

static int mc_patch_branches(McCtx *ctx) {
    size_t i;
    if (!ctx) return -1;
    for (i = 0; i < ctx->branch_count; i++) {
        size_t rel_off = ctx->branches[i].rel_off;
        int rel_width = ctx->branches[i].rel_width;
        int label_id = ctx->branches[i].label_id;
        int64_t disp;
        if (label_id < 0 || (size_t)label_id >= ctx->label_count) return -1;
        if (!ctx->labels[label_id].bound) return -1;
        if (!(rel_width == 2 || rel_width == 4 || rel_width == 18 || rel_width == 19 || rel_width == 26)) return -1;
        if (rel_width == 18) {
            if (mc_patch_a64_b19(&ctx->code, rel_off, (int64_t)ctx->labels[label_id].pos, 0) != 0) return -1;
            continue;
        }
        if (rel_width == 19) {
            if (mc_patch_a64_b19(&ctx->code, rel_off, (int64_t)ctx->labels[label_id].pos, 1) != 0) return -1;
            continue;
        }
        if (rel_width == 26) {
            if (mc_patch_a64_b26(&ctx->code, rel_off, (int64_t)ctx->labels[label_id].pos) != 0) return -1;
            continue;
        }
        disp = (int64_t)ctx->labels[label_id].pos - (int64_t)(rel_off + (size_t)rel_width);
        if (rel_width == 2) {
            if (disp < INT16_MIN || disp > INT16_MAX) return -1;
            if (mc_patch_rel16(&ctx->code, rel_off, (int16_t)disp) != 0) return -1;
        } else {
            if (disp < INT32_MIN || disp > INT32_MAX) return -1;
            if (mc_patch_rel32(&ctx->code, rel_off, (int32_t)disp) != 0) return -1;
        }
    }
    return 0;
}

static int mc_emit_mov_acc_imm(McCtx *ctx, int64_t v) {
    if (mc_is_aarch64(ctx)) {
        uint64_t uv = (uint64_t)v;
        int shift;
        if (!ctx) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_movz(0, (uint16_t)(uv & 0xFFFFu), 0)) != 0) return -1;
        for (shift = 16; shift <= 48; shift += 16) {
            uint16_t chunk = (uint16_t)((uv >> shift) & 0xFFFFu);
            if (chunk != 0) {
                if (mc_emit_a64_insn(&ctx->code, a64_insn_movk(0, chunk, shift)) != 0) return -1;
            }
        }
        return 0;
    }
    if (!ctx) return -1;
    if (ctx->machine_bits == 16) {
        if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1;
        return mc_emit_u16(&ctx->code, (uint16_t)v);
    }
    if (ctx->machine_bits == 32) {
        if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1;
        return mc_emit_u32(&ctx->code, (uint32_t)v);
    }
    if (v >= INT32_MIN && v <= INT32_MAX) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        return mc_emit_u32(&ctx->code, (uint32_t)v);
    }
    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1;
    return mc_emit_u64(&ctx->code, (uint64_t)v);
}

static int mc_emit_mov_acc_arg(McCtx *ctx, int arg_idx) {
    int disp;
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        if (arg_idx < 0) return mc_emit_mov_acc_imm(ctx, 0);
        if (arg_idx <= 7) {
            if (arg_idx == 0) return 0;
            return mc_emit_a64_move_reg(ctx, 0, arg_idx);
        }
        /* Parameters nine and up travel on the caller's stack: the internal
         * call site pushes every argument as a 16-byte slot and pops the first
         * eight into x0-x7, so at the `bl` the remainder sits at [SP],
         * [SP+16], ... .  The prologue (STP FP,LR / MOV FP,SP) parks FP
         * exactly 16 bytes below that SP, which makes parameter k (k >= 8)
         * live at [FP + 16 + (k - 8) * 16].  Returning a zero here (the old
         * behaviour) silently dropped the ninth argument - e.g. the `h` of
         * Darwin/UI/Ct/Draw - so centered text lost its box height. */
        disp = 16 + (arg_idx - 8) * 16;
        return mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(0, 29, (uint32_t)disp, 8));
    }
    
    if (ctx->machine_bits == 64) {
        /* x86-64 SysV ABI: 前 6 个参数在寄存器中 */
        switch (arg_idx) {
            case 0: return (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xF8)) ? -1 : 0;
            case 1: return (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xF0)) ? -1 : 0;
            case 2: return (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xD0)) ? -1 : 0;
            case 3: return (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xC8)) ? -1 : 0;
            case 4: return (mc_emit_u8(&ctx->code, 0x4C) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xC0)) ? -1 : 0;
            case 5: return (mc_emit_u8(&ctx->code, 0x4C) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xC8)) ? -1 : 0;
            default:
                /* 修复：超过 6 个的参数必须从调用者的堆栈中读取！
                   堆栈布局：[RBP+0]=旧RBP, [RBP+8]=返回地址, [RBP+16]=第7个参数... */
                disp = 16 + (arg_idx - 6) * 8;
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0) return -1; // mov rax, [rbp + disp]
                if (disp >= -128 && disp <= 127) {
                    if (mc_emit_u8(&ctx->code, 0x45) != 0) return -1;
                    return mc_emit_u8(&ctx->code, (uint8_t)disp);
                } else {
                    if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
                    return mc_emit_u32(&ctx->code, (uint32_t)disp);
                }
        }
    }

    if (arg_idx < 0) return mc_emit_mov_acc_imm(ctx, 0);
    disp = mc_word_bytes(ctx) * (arg_idx + 2);
    if (ctx->machine_bits == 16) {
        if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
        if (disp >= -128 && disp <= 127) {
            if (mc_emit_u8(&ctx->code, 0x46) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)disp);
        }
        if (mc_emit_u8(&ctx->code, 0x86) != 0) return -1;
        return mc_emit_u16(&ctx->code, (uint16_t)disp);
    }
    if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
    if (disp >= -128 && disp <= 127) {
        if (mc_emit_u8(&ctx->code, 0x45) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)disp);
    }
    if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
    return mc_emit_u32(&ctx->code, (uint32_t)disp);
}

static int mc_emit_mov_acc_from_reg_id(McCtx *ctx, int reg_id) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        if (reg_id < 0 || reg_id > 31) return -1;
        if (reg_id == 0) return 0;
        return mc_emit_a64_move_reg(ctx, 0, reg_id);
    }
    if (reg_id < 0 || reg_id > 15) return -1;
    
    if (ctx->machine_bits == 16) {
        /* 16位: mov ax, reg16 -> 89 /r (反向编码通常更安全) 或 8B C0+id */
        if (reg_id > 7) return -1; /* 实模式无 R8-R15 */
        if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (reg_id & 0x7)));
    } else if (ctx->machine_bits == 32) {
        if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (reg_id & 0x7)));
    } else {
        /* 64位 */
        uint8_t rex = 0x48;
        if (reg_id > 7) rex |= 0x01;
        if (mc_emit_u8(&ctx->code, rex) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (reg_id & 0x7)));
    }
}

static int mc_emit_mov_reg_id_from_acc(McCtx *ctx, int reg_id) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        if (reg_id < 0 || reg_id > 31) return -1;
        if (reg_id == 0) return 0;
        return mc_emit_a64_move_reg(ctx, reg_id, 0);
    }
    if (reg_id < 0 || reg_id > 15) return -1;

    if (ctx->machine_bits == 16) {
        if (reg_id > 7) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (reg_id & 0x7)));
    } else if (ctx->machine_bits == 32) {
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (reg_id & 0x7)));
    } else {
        uint8_t rex = 0x48;
        if (reg_id > 7) rex |= 0x01;
        if (mc_emit_u8(&ctx->code, rex) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (reg_id & 0x7)));
    }
}

/*
 * R-41：`reg<"X"> = expr` / `var x: reg<"X", T> = expr` 的 RAX 保护原语。
 *
 * 缺陷（实测）：这类赋值的代码形如
 *     <expression> -> RAX
 *     mov X, RAX
 * 表达式求值把 RAX 当累加器，赋值结束后 RAX 里留下的是**表达式的值**。
 * 作者写的
 *     var q/rcx: reg<"rcx", UInt64> = 0
 *     var q/rax: reg<"rax", UInt64> = 1
 * 第一行会静默把 RAX 清零 —— 第二行想装 RAX 已经晚了。任何"多寄存器入口
 * 参数"的指令（CPUID、MONITOR/MWAIT、AAM、IN/OUT 的组合赋值……）都会装错。
 * 实测取证：内核里的 CPUID 能力探测以 EAX=0 执行（拿到叶 0 的结果），
 * 能力位读成 0x6 而不是真值 0xD；同一族缺陷此前以 R-37/R-38/R-39 的形式
 * 反复出现（wrmsr 装不对、比较踩掉 RCX、reg<"rax"> 读成 per-CPU 地址）。
 *
 * 修复：目标是固定寄存器且既不是 RAX（值本来就在 RAX）也不是 RSP
 * （改 RSP 之后再 pop 会落在**新的**栈上，会破坏调用方刚构造好的帧，
 * 例如 ring3/enter 的 iretq 帧）时，求值前 `push rax`、赋值后 `pop rax`。
 * 栈严格成对；局部变量一律经 RBP 寻址（RSP 不参与），因此不改变任何偏移；
 * 被调用者的栈传参位于其 RBP 之上，也不受这一次额外压栈影响。
 * 16/32 位模式语义相同（push/pop 累加器）。aarch64 不受影响：
 * `mov X, x0` 不破坏 x0。
 */
#define MC_ACC_GUARD_RAX 0
#define MC_ACC_GUARD_RSP 4

static int mc_acc_guard_needed(McCtx *ctx, int reg_id) {
    if (!ctx || mc_is_aarch64(ctx)) return 0;
    if (reg_id < 0) return 0;
    if (reg_id == MC_ACC_GUARD_RAX) return 0;   /* 目标就是 RAX：无需保存 */
    if (reg_id == MC_ACC_GUARD_RSP) return 0;   /* 目标含 RSP：pop 会落在新栈上，禁止 */
    return 1;
}

static int mc_emit_preserve_acc_begin(McCtx *ctx, int reg_id) {
    if (!mc_acc_guard_needed(ctx, reg_id)) return 0;
    return mc_emit_u8(&ctx->code, 0x50);        /* push rax */
}

static int mc_emit_preserve_acc_end(McCtx *ctx, int reg_id) {
    if (!mc_acc_guard_needed(ctx, reg_id)) return 0;
    return mc_emit_u8(&ctx->code, 0x58);        /* pop rax */
}

static int mc_emit_load_acc_from_stack(McCtx *ctx, int32_t stack_offset) {
    if (!ctx || stack_offset >= 0) return -1;
    if (mc_is_aarch64(ctx)) {
        return mc_emit_a64_memop_disp(ctx, 1, 0, 29, stack_offset, 8);
    }
    
    if (ctx->machine_bits == 16) {
        /* 16位实模式使用 BP 寄存器寻址: mov ax, [bp + disp] */
        if (stack_offset >= -128 && stack_offset <= 127) {
            /* mov ax, [bp+disp8] -> 8B 46 (disp8) */
            if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x46) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)stack_offset);
        } else {
            /* mov ax, [bp+disp16] -> 8B 86 (disp16) */
            if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x86) != 0) return -1;
            return mc_emit_u16(&ctx->code, (uint16_t)stack_offset);
        }
    } else if (ctx->machine_bits == 32) {
        /* 32位模式: mov eax, [ebp + disp] */
        if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
        if (stack_offset >= -128 && stack_offset <= 127) {
            if (mc_emit_u8(&ctx->code, 0x45) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)stack_offset);
        }
        if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
        return mc_emit_u32(&ctx->code, (uint32_t)stack_offset);
    } else {
        /* 64位模式 */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
        if (stack_offset >= -128) {
            if (mc_emit_u8(&ctx->code, 0x45) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)stack_offset);
        }
        if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
        return mc_emit_u32(&ctx->code, (uint32_t)stack_offset);
    }
}

static int mc_emit_store_acc_to_stack(McCtx *ctx, int32_t stack_offset) {
    if (!ctx || stack_offset >= 0) return -1;
    if (mc_is_aarch64(ctx)) {
        return mc_emit_a64_memop_disp(ctx, 0, 0, 29, stack_offset, 8);
    }

    if (ctx->machine_bits == 16) {
        /* 16位: mov [bp + disp], ax */
        if (stack_offset >= -128 && stack_offset <= 127) {
            /* 89 46 (disp8) */
            if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x46) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)stack_offset);
        } else {
            /* 89 86 (disp16) */
            if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x86) != 0) return -1;
            return mc_emit_u16(&ctx->code, (uint16_t)stack_offset);
        }
    } else if (ctx->machine_bits == 32) {
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (stack_offset >= -128 && stack_offset <= 127) {
            if (mc_emit_u8(&ctx->code, 0x45) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)stack_offset);
        }
        if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
        return mc_emit_u32(&ctx->code, (uint32_t)stack_offset);
    } else {
        /* 64位 */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (stack_offset >= -128) {
            if (mc_emit_u8(&ctx->code, 0x45) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)stack_offset);
        }
        if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
        return mc_emit_u32(&ctx->code, (uint32_t)stack_offset);
    }
}

static int mc_emit_pop_argreg(McCtx *ctx, int arg_idx) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        if (arg_idx < 0 || arg_idx > 7) return -1;
        return mc_emit_a64_pop_reg(ctx, arg_idx);
    }
    if (ctx->machine_bits != 64) return -1;
    switch (arg_idx) {
        case 0: return mc_emit_u8(&ctx->code, 0x5F);
        case 1: return mc_emit_u8(&ctx->code, 0x5E);
        case 2: return mc_emit_u8(&ctx->code, 0x5A);
        case 3: return mc_emit_u8(&ctx->code, 0x59);
        case 4: return (mc_emit_u8(&ctx->code, 0x41) || mc_emit_u8(&ctx->code, 0x58)) ? -1 : 0;
        case 5: return (mc_emit_u8(&ctx->code, 0x41) || mc_emit_u8(&ctx->code, 0x59)) ? -1 : 0;
        default: return -1;
    }
}

static int mc_emit_pop_win_argreg(McCtx *ctx, int arg_idx) {
    if (!ctx || !mc_is_x64(ctx)) return -1;
    switch (arg_idx) {
        case 0: return mc_emit_u8(&ctx->code, 0x59); /* rcx */
        case 1: return mc_emit_u8(&ctx->code, 0x5A); /* rdx */
        case 2: return (mc_emit_u8(&ctx->code, 0x41) || mc_emit_u8(&ctx->code, 0x58)) ? -1 : 0; /* r8 */
        case 3: return (mc_emit_u8(&ctx->code, 0x41) || mc_emit_u8(&ctx->code, 0x59)) ? -1 : 0; /* r9 */
        default: return -1;
    }
}

/* ============================================================================
 * `win/call` and `darwin/call` -- indirect calls through a function address.
 *
 *   win/call(target, a0, a1, ...)          Microsoft x64 C ABI
 *   win/call<T>(target, a0, a1, ...)       same, result class T
 *   darwin/call(target, a0, a1, ...)       AAPCS64 C ABI
 *   darwin/call<T>(target, a0, a1, ...)    same, result class T
 *
 * `target` is the first argument and is an integer/pointer expression (the
 * function address).  The remaining arguments are classified exactly like
 * external-call arguments, from the *static expression type*:
 *
 *   * Float32 / Float values  -> xmm / s registers (win: by argument slot,
 *                               darwin: in float-argument order)
 *   * Float64 / Double        -> xmm / d registers likewise
 *   * everything else         -> integer registers, then the stack
 *
 * An unnameable argument type is treated as an integer (fail-closed: it is
 * never guessed to be floating point and never dropped).
 *
 * RESULT CONVENTION.  The plain form returns the *integer* result in RAX (X0
 * on darwin).  A function whose result is floating point returns it in
 * xmm0/d0, and because the internal soft-float convention keeps float values
 * as their raw IEEE-754 bits in a GPR, the typed form `win/call<Float>` /
 * `win/call<Double>` / `darwin/call<Float>` / `darwin/call<Double>` moves
 * xmm0/s0/d0 into RAX as those raw bits.  Without the suffix the compiler must
 * assume an integer result, so a float-returning callee needs the suffix.
 *
 * Float32 arguments are passed as their 32-bit bits (low 32 bits of the
 * value); Float64 arguments as their 64-bit bits.  A bare float literal is a
 * Float64 value (the language's literal rule), so a Float32 parameter needs an
 * explicitly typed `Float` expression, not a literal.
 * ========================================================================== */

/* True when `callee` names builtin `base`, plainly or with a `<T>` suffix. */
static int mc_builtin_call_is(const char *callee, const char *base) {
    size_t n;
    if (!callee || !base) return 0;
    n = strlen(base);
    if (strncmp(callee, base, n) != 0) return 0;
    return callee[n] == '\0' || callee[n] == '<';
}

/* Result class named by `base<T>`, or MC_SC_UNKNOWN for the plain form. */
static McScalarClass mc_builtin_call_result_class(const char *callee, const char *base) {
    size_t n, len;
    const char *lt, *gt;
    char buf[64];
    if (!callee || !base) return MC_SC_UNKNOWN;
    n = strlen(base);
    if (strncmp(callee, base, n) != 0 || callee[n] != '<') return MC_SC_UNKNOWN;
    lt = callee + n + 1;
    gt = strrchr(lt, '>');
    if (!gt || gt <= lt) return MC_SC_UNKNOWN;
    len = (size_t)(gt - lt);
    if (len == 0 || len >= sizeof(buf)) return MC_SC_UNKNOWN;
    memcpy(buf, lt, len);
    buf[len] = '\0';
    return mc_scalar_class_from_type_name(buf);
}

/* Microsoft x64 argument registers, by argument slot 0..3. */
static int mc_win_argreg_id(int slot) {
    switch (slot) {
        case 0: return 1;    /* rcx */
        case 1: return 2;    /* rdx */
        case 2: return 8;    /* r8  */
        case 3: return 9;    /* r9  */
        default: return -1;
    }
}

/* `pop r11` -- park the indirect call target out of the argument registers. */
static int mc_emit_pop_r11(McCtx *ctx) {
    if (mc_emit_u8(&ctx->code, 0x41) != 0) return -1;
    return mc_emit_u8(&ctx->code, 0x5B);
}

/* `call r11` -- indirect call whose target is already parked in R11. */
static int mc_emit_call_r11(McCtx *ctx) {
    if (mc_emit_u8(&ctx->code, 0x41) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xFF) != 0) return -1;
    return mc_emit_u8(&ctx->code, 0xD3);
}

/*
 * `win/call[(<T>)](target, args...)` on x86-64: Microsoft x64 indirect call.
 *
 * Slot assignment is positional: argument slot i < 4 lives in the register for
 * that slot (rcx/rdx/r8/r9 for integers, xmm0..xmm3 for floats), and every
 * argument from slot 4 on is stored in its own 8-byte stack slot at
 * [rsp+32], [rsp+40], ... above the 32-byte home space.  This is the same
 * layout mc_emit_pe_import_call uses for direct imports.
 */
static int mc_emit_win_indirect_call(McCtx *ctx, ASTNode *expr, McScalarClass result) {
    int total;
    int reg_args;
    int stack_args;
    int pad;
    int i;
    int cleanup;
    McScalarClass cls[32];

    if (!ctx || !expr || expr->type != AST_CALL) return -1;
    if (!mc_is_x64(ctx)) {
        mc_error(ctx, expr, "`win/call` is only defined for x86-64 Windows targets");
        return -1;
    }
    if (ctx->target_format != FORMAT_EXE && ctx->target_format != FORMAT_WSYS) {
        mc_error(ctx, expr, "`win/call` requires a Windows PE target (--format exe)");
        return -1;
    }
    if (expr->data.call.arg_count < 1 || !expr->data.call.args ||
        !expr->data.call.args[0]) {
        mc_error(ctx, expr, "`win/call` needs a function-address argument: win/call(target, args...)");
        return -1;
    }
    total = expr->data.call.arg_count - 1;
    if (total > (int)(sizeof(cls) / sizeof(cls[0]))) {
        mc_error(ctx, expr, "`win/call` supports at most %d arguments",
                 (int)(sizeof(cls) / sizeof(cls[0])));
        return -1;
    }
    for (i = 0; i < total; i++) {
        ASTNode *arg = expr->data.call.args[i + 1];
        if (!arg) {
            mc_error(ctx, expr, "`win/call` argument %d is missing", i + 1);
            return -1;
        }
        cls[i] = mc_expr_scalar_class(ctx, arg);
    }

    reg_args = total < 4 ? total : 4;
    stack_args = total - reg_args;

    /* RSP is 0 (framed) or 8 (frameless) mod 16 at a statement point.  The
     * argument pushes and the popped-back target cancel out; what remains is
     * 8*stack_args plus the 32-byte home space, so one 8-byte slot below the
     * arguments fixes the parity. */
    pad = ((ctx->func_rsp_parity + stack_args) & 1) ? 8 : 0;
    if (pad > 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)pad) != 0) return -1;
    }

    /* Push the call arguments right-to-left, then the target on top. */
    for (i = total; i >= 1; i--) {
        if (mc_emit_expr(ctx, expr->data.call.args[i]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;   /* push rax */
    }
    if (mc_emit_expr(ctx, expr->data.call.args[0]) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;       /* push rax (target) */
    if (mc_emit_pop_r11(ctx) != 0) return -1;               /* pop r11 (target) */
    for (i = 0; i < reg_args; i++) {
        if (mc_emit_pop_win_argreg(ctx, i) != 0) return -1;
    }
    /* Slot N's integer register now holds arg N; float slots move their bits
     * into the matching XMM register.  The GPR copy is dead by ABI. */
    for (i = 0; i < reg_args; i++) {
        int gpr = mc_win_argreg_id(i);
        if (gpr < 0) return -1;
        if (cls[i] == MC_SC_F32) {
            if (mc_x86_movd_xmm_gpr(ctx, i, gpr, 1) != 0) return -1;
        } else if (cls[i] == MC_SC_F64) {
            if (mc_x86_movq_xmm_gpr(ctx, i, gpr, 1) != 0) return -1;
        }
    }

    /* Home space; the stacked arguments are now at [rsp+32] onwards. */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;
    if (mc_emit_call_r11(ctx) != 0) return -1;

    cleanup = 32 + stack_args * 8 + pad;
    if (cleanup <= 127) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, (uint8_t)cleanup) != 0) return -1;
    } else {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x81) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u32(&ctx->code, (uint32_t)cleanup) != 0) return -1;
    }

    /* The C ABI returns floating point in xmm0.  The internal soft-float
     * convention stores the value as its raw bits in RAX. */
    if (result == MC_SC_F32) return mc_x86_movd_xmm_gpr(ctx, 0, 0, 0);
    if (result == MC_SC_F64) return mc_x86_movq_xmm_gpr(ctx, 0, 0, 0);
    return 0;
}

/*
 * Windows x64 PE-import call site.
 *
 * The ABI here is Microsoft x64, NOT the SysV ordering the generic call path
 * uses for the compiler's own functions: the first four arguments live in
 * RCX/RDX/R8/R9, arguments five and up are stacked, the caller owns a 32-byte
 * home space immediately above the return address, and RSP must be 16-byte
 * aligned at the call instruction.
 *
 * The import call itself is emitted directly as `FF 15 disp32` (call qword ptr
 * [rip+disp32], 6 bytes) with a zero displacement that the PE weaver fills with
 * the final IAT RVA.  It must never be produced by rewriting an already-emitted
 * 5-byte `E8 rel32`: that rewrite consumes one byte past the call and silently
 * eats the next instruction (observed: every `push rax` that compares a DLL
 * return value was swallowed).
 */
static int mc_emit_pe_import_call(McCtx *ctx, ASTNode *expr,
                                  const char *dll, const char *symbol) {
    const McFuncSig *csig;
    int total_args;
    int reg_args;
    int stack_args;
    int pad;
    int cleanup;
    int i;
    size_t call_off;
    McScalarClass cls[32];
    McScalarClass result = MC_SC_UNKNOWN;

    if (!ctx || !ctx->runtime || !expr || expr->type != AST_CALL || !dll || !symbol) return -1;
    total_args = expr->data.call.arg_count;
    if (total_args < 0) return -1;
    if (total_args > (int)(sizeof(cls) / sizeof(cls[0]))) {
        mc_error(ctx, expr, "external call '%s!%s' has too many arguments (%d)",
                 dll, symbol, total_args);
        return -1;
    }
    reg_args = total_args < 4 ? total_args : 4;
    stack_args = total_args - reg_args;

    /* Argument classes come from the declared extern parameter types.  A
     * parameter outside the declared list (a variadic call, as the Darwin
     * runtime does with open/fcntl/ioctl) is passed as an integer, which is
     * the pre-existing behaviour and the only safe default: a float is never
     * guessed. */
    csig = (expr->data.call.func && expr->data.call.func->type == AST_IDENT)
               ? mc_find_func_sig(ctx, expr->data.call.func->data.ident.name)
               : NULL;
    for (i = 0; i < total_args; i++) {
        cls[i] = MC_SC_UNKNOWN;
        if (csig && i < csig->param_count && csig->param_types && csig->param_types[i])
            cls[i] = mc_scalar_class_from_type_name(csig->param_types[i]);
    }
    if (csig && csig->return_type)
        result = mc_scalar_class_from_type_name(csig->return_type);

    /* RSP is already 0 (framed body) or 8 (frameless) mod 16.  The pushed
     * register args and the 32-byte home space consume 8*stack_args + 32;
     * one 8-byte slot below the pushed arguments fixes the parity. */
    pad = ((ctx->func_rsp_parity + stack_args) & 1) ? 8 : 0;
    if (pad > 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)pad) != 0) return -1;
    }

    for (i = total_args - 1; i >= 0; i--) {
        if (mc_emit_expr(ctx, expr->data.call.args[i]) != 0) return -1;
        if (csig && i < csig->param_count &&
            mc_emit_coerce_acc_to_type(ctx,
                                       mc_expr_scalar_class(ctx, expr->data.call.args[i]),
                                       csig->param_types[i]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* push rax */
    }

    for (i = 0; i < reg_args; i++) {
        if (mc_emit_pop_win_argreg(ctx, i) != 0) return -1;
    }
    /* Microsoft x64 assigns a floating-point argument to the XMM register of
     * its *slot* (slot i -> xmm i), while the integer register of that slot
     * still advances.  The soft-float value is in the slot's GPR, so move its
     * bits across; the GPR copy is dead by ABI and is left alone. */
    for (i = 0; i < reg_args; i++) {
        int gpr = mc_win_argreg_id(i);
        if (gpr < 0) return -1;
        if (cls[i] == MC_SC_F32) {
            if (mc_x86_movd_xmm_gpr(ctx, i, gpr, 1) != 0) return -1;
        } else if (cls[i] == MC_SC_F64) {
            if (mc_x86_movq_xmm_gpr(ctx, i, gpr, 1) != 0) return -1;
        }
    }

    /* The still-stacked arguments (arg 5..) now sit exactly 32 bytes above RSP
     * once the home space is allocated: [rsp+32] is the 5th argument. */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;

    call_off = ctx->code.size;
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0x15) != 0 ||
        mc_emit_u32(&ctx->code, 0) != 0) return -1;
    if (codegen_runtime_add_pe_import(ctx->runtime, (uint32_t)call_off, dll, symbol) != 0) {
        mc_error(ctx, expr, "out of memory recording PE import '%s!%s'", dll, symbol);
        return -1;
    }

    cleanup = 32 + stack_args * 8 + pad;
    if (cleanup <= 127) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, (uint8_t)cleanup) != 0) return -1;
    } else {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x81) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u32(&ctx->code, (uint32_t)cleanup) != 0) return -1;
    }
    /* A floating-point result arrives in xmm0; internal callers expect the raw
     * IEEE-754 bits in RAX (the soft-float convention). */
    if (result == MC_SC_F32) return mc_x86_movd_xmm_gpr(ctx, 0, 0, 0);
    if (result == MC_SC_F64) return mc_x86_movq_xmm_gpr(ctx, 0, 0, 0);
    return 0;
}

/* Return 1 when `target_name` is an extern bound to a dynamic (DLL) host
 * library and therefore must use the Microsoft x64 import call sequence.
 * Return 0 for internal/static/unbound calls so the generic path (and its
 * fail-closed diagnostics) still owns them. */
static int mc_pe_import_target(McCtx *ctx, const char *target_name,
                               const char **dll_out, const char **symbol_out) {
    McExternDecl *ext;
    CodegenHostLibrary *lib;
    if (!ctx || !ctx->runtime || !target_name) return 0;
    if (!mc_is_x64(ctx)) return 0;
    if (ctx->target_format != FORMAT_EXE && ctx->target_format != FORMAT_WSYS) return 0;
    ext = codegen_runtime_find_extern(ctx->runtime, target_name);
    if (!ext || ext->mode == 2) return 0;
    lib = codegen_runtime_find_library(ctx->runtime, ext->dylib);
    if (!lib || lib->kind != 1) return 0;
    if (dll_out) *dll_out = lib->dll_name ? lib->dll_name : ext->dylib;
    if (symbol_out) *symbol_out = ext->symbol ? ext->symbol : ext->name;
    return 1;
}

static int mc_emit_load_portal_slot_to_rax(McCtx *ctx, uint8_t slot_offset) {
    if (!ctx || !mc_is_x64(ctx)) return -1;
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, slot_offset) != 0) return -1;
    return 0;
}

static int mc_emit_exe_portal_call(McCtx *ctx,
                                   uint8_t slot_offset,
                                   ASTNode *call_expr,
                                   int implicit_current_process) {
    int i;
    int total_args;
    int reg_args;
    int stack_args;
    int shadow_bytes;
    int padding_bytes;
    
    if (!ctx || !call_expr || !mc_is_x64(ctx) || call_expr->type != AST_CALL) return -1;

    total_args = call_expr->data.call.arg_count + (implicit_current_process ? 1 : 0);
    reg_args = total_args;
    if (reg_args > 4) reg_args = 4;
    stack_args = total_args - reg_args;
    if (stack_args < 0) stack_args = 0;
    padding_bytes = (stack_args & 1) ? 8 : 0;

    if (padding_bytes > 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)padding_bytes) != 0) return -1;
    }

    for (i = call_expr->data.call.arg_count - 1; i >= 0; i--) {
        if (mc_emit_expr(ctx, call_expr->data.call.args[i]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* push rax */
    }

    if (implicit_current_process) {
        if (mc_emit_u8(&ctx->code, 0x6A) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0) return -1; /* push -1 */
    }

    for (i = 0; i < reg_args; i++) {
        if (mc_emit_pop_win_argreg(ctx, i) != 0) return -1;
    }

    if (mc_emit_load_portal_slot_to_rax(ctx, slot_offset) != 0) return -1;

    shadow_bytes = 32;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)shadow_bytes) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* call rax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x81) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u32(&ctx->code, (uint32_t)(shadow_bytes + stack_args * 8 + padding_bytes)) != 0) return -1;
    return 0;
}

static int mc_emit_call_target(McCtx *ctx, const char *target) {
    size_t off;
    int rel_width;
    if (!ctx || !target) return -1;
    if (mc_is_aarch64(ctx)) {
        off = ctx->code.size;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_bl(0)) != 0) return -1;
        return mc_ctx_add_call_fixup(ctx, target, off, 26);
    }
    if (mc_emit_u8(&ctx->code, 0xE8) != 0) return -1;
    off = ctx->code.size;
    if (ctx->machine_bits == 16) {
        rel_width = 2;
        if (mc_emit_u16(&ctx->code, 0) != 0) return -1;
    } else {
        rel_width = 4;
        if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
    }
    return mc_ctx_add_call_fixup(ctx, target, off, rel_width);
}

/* Emit a call to an unresolved host symbol and record it for the weaver.
 *
 * Unlike `mc_emit_call_target`, this does not go through `mc_resolve_calls`:
 * the ABI runtime (print/exit) knows the symbol is external by construction.
 * The instruction's displacement is left zero; the target-format weaver patches
 * it once the stub/GOT addresses are known. */
static int mc_emit_external_call(McCtx *ctx, const char *symbol, const char *dylib) {
    size_t off;
    if (!ctx || !ctx->runtime || !symbol) return -1;
    if (mc_is_aarch64(ctx)) {
        off = ctx->code.size;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_bl(0)) != 0) return -1;
        return codegen_runtime_add_call(ctx->runtime, (uint32_t)off, 26, symbol, dylib);
    }
    if (ctx->machine_bits != 64) return -1; /* hosted x86-64 only for now */
    if (mc_emit_u8(&ctx->code, 0xE8) != 0) return -1;
    off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
    return codegen_runtime_add_call(ctx->runtime, (uint32_t)off, 4, symbol, dylib);
}

/* ============================================================================
 * AAPCS64 C-ABI call emission (macOS external dylib calls and `darwin/call`).
 *
 * Internal Aethelium calls keep the soft-float convention (float values as
 * IEEE-754 bits in X0..); this emitter is ONLY used for calls that leave the
 * language: an `extern func` bound to a dynamic dylib, or the `darwin/call`
 * builtin.
 *
 *   * integer/pointer args -> x0..x7, in integer-argument order
 *   * Float32 args         -> s0..s7, in float-argument order
 *   * Float64 args         -> d0..d7, in float-argument order
 *   * arguments beyond the eighth of their class -> the stack, 8-byte slots,
 *     in argument order at [sp], [sp+8], ...
 *   * Float64 result in d0 / Float32 result in s0 -> X0 raw bits
 *   * SP is 16-byte aligned at the `bl`/`blr`
 *
 * `arg_base` is the index of the first call argument in `call->args` (0 for an
 * extern, 1 for `darwin/call`, whose args[0] is the function address).
 * `sig` supplies the declared parameter/return types for an extern; when it is
 * NULL (darwin/call) argument classes come from the static expression types.
 * For an extern, arguments past the declared parameter list are variadic and
 * pass as integers (the pre-existing behaviour).
 * `symbol`/`dylib` non-NULL emits a direct `bl` to a host symbol; NULL emits
 * `blr x9` through the parked target address.
 * ========================================================================== */
static int mc_emit_a64_c_abi_call(McCtx *ctx, ASTNode *call, int arg_base,
                                  const McFuncSig *sig,
                                  const char *symbol, const char *dylib,
                                  McScalarClass result) {
    int n;
    int i;
    int gpr_used = 0;
    int fp_used = 0;
    int stack_count = 0;
    int gpr_slot[32];
    int fp_slot[32];
    int stacked[32];
    McScalarClass cls[32];
    int total;
    int staging_off;
    int stack_index;

    if (!ctx || !call || call->type != AST_CALL) return -1;
    if (!mc_is_aarch64(ctx)) {
        mc_error(ctx, call, "the AAPCS64 C ABI is only available on AArch64 targets");
        return -1;
    }
    n = call->data.call.arg_count - arg_base;
    if (n < 0) return -1;
    if (n > (int)(sizeof(cls) / sizeof(cls[0]))) {
        mc_error(ctx, call, "external call has too many arguments (%d)", n);
        return -1;
    }

    for (i = 0; i < n; i++) {
        ASTNode *arg = call->data.call.args[arg_base + i];
        McScalarClass c = MC_SC_UNKNOWN;
        if (arg && sig && i < sig->param_count && sig->param_types && sig->param_types[i])
            c = mc_scalar_class_from_type_name(sig->param_types[i]);
        else if (arg && !sig)
            c = mc_expr_scalar_class(ctx, arg);
        cls[i] = c;
        gpr_slot[i] = -1;
        fp_slot[i] = -1;
        stacked[i] = 0;
        if (c == MC_SC_F32 || c == MC_SC_F64) {
            if (fp_used < 8) {
                fp_slot[i] = fp_used++;
            } else {
                stacked[i] = 1;
                stack_count++;
            }
        } else {
            if (gpr_used < 8) {
                gpr_slot[i] = gpr_used++;
            } else {
                stacked[i] = 1;
                stack_count++;
            }
        }
    }
    /*
     * Stack frame.  AArch64 faults on ANY load/store that uses SP as its base
     * while SP is not 16-byte aligned, so the argument staging area uses
     * 16-byte slots.  The AAPCS64 stack-argument area needs 8-byte slots and
     * must start at the call-time SP, so it is reserved *below* the staging
     * area: with N arguments and K stack arguments,
     *
     *     [SP            .. SP+8K)            final stack arguments
     *     [SP+8K          .. SP+8K+16N)       staging, argument i at +16i
     *
     * (rounded up to 16).  Evaluating right-to-left writes the staging slots;
     * the register arguments are then loaded from staging, and the stack
     * arguments are copied down to their final 8-byte slots (destinations are
     * strictly below every staging source, so the copy cannot clobber a value
     * that has not been read yet).  SP never moves unaligned.
     */
    total = 16 * n + 8 * stack_count;
    total = (total + 15) & ~15;
    staging_off = total - 16 * n;
    if (total > 0) {
        if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, (uint16_t)total)) != 0) return -1;
    }

    for (i = n - 1; i >= 0; i--) {
        ASTNode *arg = call->data.call.args[arg_base + i];
        if (mc_emit_expr(ctx, arg) != 0) return -1;
        if (sig && i < sig->param_count && sig->param_types &&
            mc_emit_coerce_acc_to_type(ctx,
                                       mc_expr_scalar_class(ctx, arg),
                                       sig->param_types[i]) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code,
                             a64_insn_str_imm(0, 31,
                                              (uint32_t)(staging_off + 16 * i), 8)) != 0)
            return -1;
    }
    if (arg_base > 0) {
        /* darwin/call: the target is evaluated last and parked in x9 (never a
         * destination register for the eight register arguments). */
        if (mc_emit_expr(ctx, call->data.call.args[0]) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_mov_reg(9, 0)) != 0) return -1;
    }

    for (i = 0; i < n; i++) {
        if (gpr_slot[i] >= 0) {
            if (mc_emit_a64_insn(&ctx->code,
                                 a64_insn_ldr_imm(gpr_slot[i], 31,
                                                  (uint32_t)(staging_off + 16 * i), 8)) != 0)
                return -1;
        } else if (fp_slot[i] >= 0) {
            /* Float argument: raw bits in the staging slot bridge GPR -> FP. */
            if (mc_emit_a64_insn(&ctx->code,
                                 a64_insn_ldr_imm(10, 31,
                                                  (uint32_t)(staging_off + 16 * i), 8)) != 0)
                return -1;
            if (cls[i] == MC_SC_F32) {
                if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_s_from_w(fp_slot[i], 10)) != 0) return -1;
            } else {
                if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(fp_slot[i], 10)) != 0) return -1;
            }
        }
    }

    stack_index = 0;
    for (i = 0; i < n; i++) {
        if (!stacked[i]) continue;
        if (mc_emit_a64_insn(&ctx->code,
                             a64_insn_ldr_imm(10, 31,
                                              (uint32_t)(staging_off + 16 * i), 8)) != 0)
            return -1;
        if (mc_emit_a64_insn(&ctx->code,
                             a64_insn_str_imm(10, 31, (uint32_t)(8 * stack_index), 8)) != 0)
            return -1;
        stack_index++;
    }

    if (symbol) {
        if (mc_emit_external_call(ctx, symbol, dylib) != 0) return -1;
    } else {
        if (mc_emit_a64_insn(&ctx->code, a64_insn_blr(9)) != 0) return -1;
    }

    if (total > 0) {
        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, (uint16_t)total)) != 0) return -1;
    }

    /* C returns floating point in s0/d0; the internal soft-float convention
     * keeps the value as its raw bits in X0. */
    if (result == MC_SC_F32)
        return mc_emit_a64_insn(&ctx->code, a64_insn_fmov_w_from_s(0, 0));
    if (result == MC_SC_F64)
        return mc_emit_a64_insn(&ctx->code, a64_insn_fmov_x_from_d(0, 0));
    return 0;
}

/* Runtime service names are profile data, never compiler constants. */
static const char *mc_runtime_write_symbol(const McCtx *ctx) {
    return (ctx && ctx->runtime && ctx->runtime->abi) ? ctx->runtime->abi->write.symbol : NULL;
}
static const char *mc_runtime_write_dylib(const McCtx *ctx) {
    return (ctx && ctx->runtime && ctx->runtime->abi) ? ctx->runtime->abi->write.dylib : NULL;
}

static int mc_emit_vmovdqu_ymm_from_rax(McCtx *ctx, int vec_reg_id) {
    uint8_t modrm;
    if (!ctx || !mc_is_x64(ctx) || vec_reg_id < 0 || vec_reg_id > 7) return -1;
    modrm = (uint8_t)(0x00 | ((vec_reg_id & 7) << 3) | 0x00); /* [rax] */
    if (mc_emit_u8(&ctx->code, 0xC5) != 0 || mc_emit_u8(&ctx->code, 0xFD) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x6F) != 0) return -1;
    return mc_emit_u8(&ctx->code, modrm);
}

static int mc_emit_vmovdqu_ymm_to_rax(McCtx *ctx, int vec_reg_id) {
    uint8_t modrm;
    if (!ctx || !mc_is_x64(ctx) || vec_reg_id < 0 || vec_reg_id > 7) return -1;
    modrm = (uint8_t)(0x00 | ((vec_reg_id & 7) << 3) | 0x00); /* [rax] */
    if (mc_emit_u8(&ctx->code, 0xC5) != 0 || mc_emit_u8(&ctx->code, 0xFD) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x7F) != 0) return -1;
    return mc_emit_u8(&ctx->code, modrm);
}

/* 新增：生成 vmovntdq ymm, [rax] 非时序向量写入指令（绕过缓存，直接写入 PCIe 显存） */
static int mc_emit_vmovntdq_ymm_to_rax(McCtx *ctx, int vec_reg_id) {
    uint8_t modrm;
    if (!ctx || !mc_is_x64(ctx) || vec_reg_id < 0 || vec_reg_id > 7) return -1;
    modrm = (uint8_t)(0x00 | ((vec_reg_id & 7) << 3) | 0x00); /* [rax] */
    if (mc_emit_u8(&ctx->code, 0xC5) != 0 || mc_emit_u8(&ctx->code, 0xFD) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xE7) != 0) return -1;  /* 0xE7 = vmovntdq (Non-Temporal) */
    return mc_emit_u8(&ctx->code, modrm);
}

static int mc_emit_epilogue(McCtx *ctx) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        /* Fix fatal SP restoration bug: explicitly use a64_insn_add_imm to avoid
           potential macro expansion issues with a64_insn_mov_sp_from_reg that
           caused 'add sp, sp, #0' instead of 'add sp, x29, #0'. */
        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 29, 0)) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, A64_INSN_LDP_FP_LR_POST16) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, A64_INSN_RET);
    }
    if (mc_emit_u8(&ctx->code, 0xC9) != 0) return -1; /* leave */
    if (mc_emit_u8(&ctx->code, 0xC3) != 0) return -1; /* ret */
    return 0;
}

static int mc_emit_expr(McCtx *ctx, ASTNode *expr);
static int mc_emit_stmt(McCtx *ctx, ASTNode *stmt);

static int mc_emit_store_acc_to_base_disp_width(McCtx *ctx, int base_reg, int32_t disp, uint32_t width) {
    uint8_t rex;
    uint8_t modrm_rm;
    if (!ctx || !mc_is_x64(ctx)) return -1;
    rex = (width == 8) ? 0x48 : 0x00;
    if (base_reg > 7) rex |= 0x01;
    if (width == 1) {
        if (rex && mc_emit_u8(&ctx->code, rex) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x88) != 0) return -1;
    } else if (width == 2) {
        if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1;
        if (rex && mc_emit_u8(&ctx->code, rex) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
    } else {
        if (rex && mc_emit_u8(&ctx->code, rex) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
    }
    modrm_rm = base_reg & 7;
    if (disp >= -128 && disp <= 127) {
        if (mc_emit_u8(&ctx->code, 0x40 | modrm_rm) != 0) return -1;
        return mc_emit_u8(&ctx->code, (uint8_t)disp);
    } else {
        if (mc_emit_u8(&ctx->code, 0x80 | modrm_rm) != 0) return -1;
        return mc_emit_u32(&ctx->code, (uint32_t)disp);
    }
}

static int mc_is_struct_init_call(McCtx *ctx, ASTNode *expr, McStructInfo **out_st) {
    if (expr && expr->type == AST_CALL && expr->data.call.func && expr->data.call.func->type == AST_IDENT) {
        McStructInfo *st = mc_find_struct(ctx, expr->data.call.func->data.ident.name);
        if (st) {
            if (out_st) *out_st = st;
            return 1;
        }
    }
    return 0;
}

static int mc_is_reg_alias_type(ASTNode *type_node, ASTNode *init_node) {
    const char *type_name = NULL;
    if (type_node && type_node->type == AST_TYPE && type_node->data.type.name) {
        type_name = type_node->data.type.name;
    }
    if (!type_name && init_node &&
        init_node->type == AST_TYPECAST &&
        init_node->data.typecast.target_type &&
        init_node->data.typecast.target_type->type == AST_TYPE) {
        type_name = init_node->data.typecast.target_type->data.type.name;
    }
    return (type_name && strncmp(type_name, "reg<", 4) == 0);
}

static int mc_plan_locals_in_stmt(McCtx *ctx, ASTNode *stmt) {
    int i;
    if (!ctx || !stmt) return 0;
    switch (stmt->type) {
        case AST_PBIT_DECL: {
            const char *name = stmt->data.pbit_decl.name;
            McSymbol sym;
            if (!name) return 0;
            if (mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name)) return 0;
            memset(&sym, 0, sizeof(sym));
            sym.name = (char *)name;
            sym.kind = MC_SYM_STACK;
            sym.type_name = stmt->data.pbit_decl.is_block ? (char *)"pbit_block" : (char *)"pbit";
            
            uint32_t type_size = stmt->data.pbit_decl.is_block ? 24 : 8;
            ctx->stack_allocated += type_size;
            sym.stack_offset = -ctx->stack_allocated;
            if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
            
            if (stmt->data.pbit_decl.start_expr) {
                if (mc_plan_locals_in_stmt(ctx, stmt->data.pbit_decl.start_expr) != 0) return -1;
            }
            if (stmt->data.pbit_decl.end_expr) {
                if (mc_plan_locals_in_stmt(ctx, stmt->data.pbit_decl.end_expr) != 0) return -1;
            }
            return 0;
        }
        case AST_VAR_DECL: {
            const char *name = stmt->data.var_decl.name;
            McSymbol sym;
            char cast_type_buf[128];
            if (!name) return 0;
            if (mc_is_reg_alias_type(stmt->data.var_decl.type, stmt->data.var_decl.init)) return 0;
            if (mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name)) return 0;
            memset(&sym, 0, sizeof(sym));
            sym.name = (char *)name;
            sym.kind = MC_SYM_STACK;
            
            uint32_t type_size = 8; /* 默认 8 字节 */
            if (stmt->data.var_decl.type &&
                stmt->data.var_decl.type->type == AST_TYPE &&
                stmt->data.var_decl.type->data.type.name) {
                sym.type_name = stmt->data.var_decl.type->data.type.name;
                type_size = mc_type_size_from_name(ctx, sym.type_name);
            } else if (stmt->data.var_decl.init) {
                if (stmt->data.var_decl.init->type == AST_TYPECAST &&
                    stmt->data.var_decl.init->data.typecast.target_type &&
                    stmt->data.var_decl.init->data.typecast.target_type->type == AST_TYPE &&
                    stmt->data.var_decl.init->data.typecast.target_type->data.type.name) {
                    sym.type_name = stmt->data.var_decl.init->data.typecast.target_type->data.type.name;
                } else if (stmt->data.var_decl.init->type == AST_CALL &&
                           stmt->data.var_decl.init->data.call.func &&
                           stmt->data.var_decl.init->data.call.func->type == AST_IDENT) {
                    const char *callee = stmt->data.var_decl.init->data.call.func->data.ident.name;
                    /* cast<ptr<T>>(x) / ptr<T>(x) 形式的局部量必须记录真实目标类型
                     * （ptr<T>），而不是把转换函数名当成类型名。
                     * 否则该局部量不会被识别为指针，p[i] 会被编译成对“存放指针的
                     * 栈槽本身”取地址，而不是对指针所指内存寻址。 */
                    if (callee && (strncmp(callee, "cast<", 5) == 0 || strncmp(callee, "ptr<", 4) == 0)) {
                        const char *lt = strchr(callee, '<');
                        const char *gt = lt ? strrchr(callee, '>') : NULL;
                        if (lt && gt && gt > lt + 1) {
                            size_t inner_len = (size_t)(gt - lt - 1);
                            if (inner_len < sizeof(cast_type_buf)) {
                                memcpy(cast_type_buf, lt + 1, inner_len);
                                cast_type_buf[inner_len] = '\0';
                                sym.type_name = cast_type_buf;
                            } else {
                                sym.type_name = (char *)callee;
                            }
                        } else {
                            sym.type_name = (char *)callee;
                        }
                    } else {
                        /* Ordinary call: the local's type is the callee's declared
                         * return type, not the callee's name. */
                        const McFuncSig *vsig = callee ? mc_find_func_sig(ctx, callee) : NULL;
                        sym.type_name = (char *)((vsig && vsig->return_type)
                                                     ? vsig->return_type : callee);
                    }
                } else if (stmt->data.var_decl.init->type == AST_REFERENCE) {
                    /* SD-3: `let p = &x` must keep x's type -- including when x is
                     * a GLOBAL.  This is where `let ring = &g/keybd/upcall/ring`
                     * lost its type and `ring\consume` silently read offset 0. */
                    const char *pt = mc_reference_type_name(ctx, stmt->data.var_decl.init);
                    if (pt) sym.type_name = (char *)pt;
                } else if (stmt->data.var_decl.init->type == AST_ACCESS) {
                    sym.type_name = (char *)mc_expr_runtime_type_name(ctx, stmt->data.var_decl.init);
                } else {
                    /* Any other initializer (a binary/unary expression, a literal,
                     * ...) is typed by the rewrite-aware runtime query.  Leaving the
                     * slot untyped here made `var s = a + b` (two Doubles) an integer. */
                    sym.type_name = (char *)mc_expr_runtime_type_name(ctx, stmt->data.var_decl.init);
                }
                type_size = mc_type_size_from_name(ctx, sym.type_name);
            }
            
            /* 保证最小对齐为 8 字节，避免栈碎片错位 */
            type_size = (type_size + 7) & ~7;
            if (type_size == 0) type_size = 8;
            
            ctx->stack_allocated += type_size;
            sym.stack_offset = -ctx->stack_allocated;
            if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
            return 0;
        }
        case AST_BLOCK:
            for (i = 0; i < stmt->data.block.stmt_count; i++) {
                if (mc_plan_locals_in_stmt(ctx, stmt->data.block.statements[i]) != 0) return -1;
            }
            return 0;
        case AST_IF_STMT:
            if (mc_plan_locals_in_stmt(ctx, stmt->data.if_stmt.then_branch) != 0) return -1;
            if (stmt->data.if_stmt.else_branch &&
                mc_plan_locals_in_stmt(ctx, stmt->data.if_stmt.else_branch) != 0) return -1;
            return 0;
        case AST_WHILE_STMT:
            return mc_plan_locals_in_stmt(ctx, stmt->data.while_stmt.body);
        case AST_FOR_STMT: {
            char internal[80];
            McSymbol sym;
            if (stmt->data.for_stmt.variable) {
                /* Reserve the loop value and its limit as two 8-byte slots and
                 * register an internal symbol for the value slot.  The visible
                 * loop-variable name is bound to this slot only while the body
                 * is emitted (see mc_for_bind_name). */
                snprintf(internal, sizeof(internal), "$for$%p", (void *)stmt);
                if (!mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, internal)) {
                    memset(&sym, 0, sizeof(sym));
                    sym.name = internal;
                    sym.kind = MC_SYM_STACK;
                    sym.type_name = (char *)"UInt64";
                    ctx->stack_allocated += 8;
                    sym.stack_offset = -ctx->stack_allocated;
                    if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
                    ctx->stack_allocated += 8;   /* limit slot: var_off - 8 */
                }
            }
            if (stmt->data.for_stmt.iterable &&
                mc_plan_locals_in_stmt(ctx, stmt->data.for_stmt.iterable) != 0) return -1;
            if (stmt->data.for_stmt.body &&
                mc_plan_locals_in_stmt(ctx, stmt->data.for_stmt.body) != 0) return -1;
            return 0;
        }
        case AST_MATCH_STMT: {
            char internal[80];
            McSymbol sym;
            /* One 8-byte slot for the subject, evaluated once. */
            snprintf(internal, sizeof(internal), "$match$%p", (void *)stmt);
            if (!mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, internal)) {
                memset(&sym, 0, sizeof(sym));
                sym.name = internal;
                sym.kind = MC_SYM_STACK;
                sym.type_name = (char *)"UInt64";
                ctx->stack_allocated += 8;
                sym.stack_offset = -ctx->stack_allocated;
                if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
            }
            for (i = 0; i < stmt->data.match_stmt.case_count; i++) {
                ASTNode *cn = stmt->data.match_stmt.cases ?
                                  stmt->data.match_stmt.cases[i] : NULL;
                int j;
                if (!cn) continue;
                for (j = 0; j < cn->data.switch_case.stmt_count; j++) {
                    if (mc_plan_locals_in_stmt(ctx, cn->data.switch_case.statements[j]) != 0)
                        return -1;
                }
            }
            if (stmt->data.match_stmt.default_case) {
                ASTNode *dc = stmt->data.match_stmt.default_case;
                int j;
                for (j = 0; j < dc->data.switch_case.stmt_count; j++) {
                    if (mc_plan_locals_in_stmt(ctx, dc->data.switch_case.statements[j]) != 0)
                        return -1;
                }
            }
            return 0;
        }
        case AST_HW_BLOCK:
            for (i = 0; i < stmt->data.hw_block.stmt_count; i++) {
                if (mc_plan_locals_in_stmt(ctx, stmt->data.hw_block.statements[i]) != 0) return -1;
            }
            return 0;
        case AST_WIN_BLOCK:
            for (i = 0; i < stmt->data.win_block.stmt_count; i++) {
                if (mc_plan_locals_in_stmt(ctx, stmt->data.win_block.statements[i]) != 0) return -1;
            }
            return 0;
        case AST_SYS_BLOCK:
            for (i = 0; i < stmt->data.sys_block.stmt_count; i++) {
                if (mc_plan_locals_in_stmt(ctx, stmt->data.sys_block.statements[i]) != 0) return -1;
            }
            return 0;
        case AST_HW_MORPH_BLOCK:
            for (i = 0; i < stmt->data.hw_morph_block.stmt_count; i++) {
                if (mc_plan_locals_in_stmt(ctx, stmt->data.hw_morph_block.statements[i]) != 0) return -1;
            }
            return 0;
        default:
            return 0;
    }
}

typedef enum {
    MC_PRINT_MODE_SYSCALL = 0,
    MC_PRINT_MODE_RAW = 1,
    MC_PRINT_MODE_UEFI = 2,
    MC_PRINT_MODE_EXE_PORTAL = 3,
    MC_PRINT_MODE_WSYS_DBGPRINT = 4,
    MC_PRINT_MODE_DARWIN = 5,
    MC_PRINT_MODE_ABI_SYSCALL = 6
} McPrintMode;

typedef struct {
    ASTNode *positional[64];
    int positional_count;
    ASTNode *sep_expr;
    ASTNode *end_expr;
    ASTNode *file_expr;
    ASTNode *flush_expr;
} McPrintArgs;

typedef struct {
    const char *semantic_name;
    const char *dll_name;
    const char *host_name;
    uint32_t iat_marker;
    int min_args;
    int max_args;
    int implicit_current_process;
    int gui_call;
    int dynamic_resolution;
} ExeHostCallSpec;

typedef struct {
    const char *nt_name;
    uint8_t slot_offset;
    uint32_t iat_marker;
} ExePortalImportSpec;

static const ExePortalImportSpec g_exe_portal_imports[] = {
    { "NtWriteFile", EXE_PORTAL_SLOT_NTWRITEFILE, EXE_PORTAL_IAT_MARK_NTWRITEFILE },
    { "NtTerminateProcess", EXE_PORTAL_SLOT_NTTERMINATEPROCESS, EXE_PORTAL_IAT_MARK_NTTERMINATEPROCESS }
};

static const ExeHostCallSpec g_exe_host_aliases[] = {
    { "win/mem/alloc", "ntdll.dll", "NtAllocateVirtualMemory", EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORY, 6, 6, 0, 0, 0 },
    { "win/mem/alloc/ex", "ntdll.dll", "NtAllocateVirtualMemoryEx", EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORYEX, 7, 7, 0, 0, 0 },
    { "win/mem/free", "ntdll.dll", "NtFreeVirtualMemory", EXE_HOST_IAT_MARK_NTFREEVIRTUALMEMORY, 4, 4, 0, 0, 0 },
    { "win/mem/protect", "ntdll.dll", "NtProtectVirtualMemory", EXE_HOST_IAT_MARK_NTPROTECTVIRTUALMEMORY, 5, 5, 0, 0, 0 },
    { "win/mem/query", "ntdll.dll", "NtQueryVirtualMemory", EXE_HOST_IAT_MARK_NTQUERYVIRTUALMEMORY, 6, 6, 0, 0, 0 },
    { "win/mem/lock", "ntdll.dll", "NtLockVirtualMemory", EXE_HOST_IAT_MARK_NTLOCKVIRTUALMEMORY, 4, 4, 0, 0, 0 },
    { "win/mem/unlock", "ntdll.dll", "NtUnlockVirtualMemory", EXE_HOST_IAT_MARK_NTUNLOCKVIRTUALMEMORY, 4, 4, 0, 0, 0 },
    { "win/mem/section/create", "ntdll.dll", "NtCreateSection", EXE_HOST_IAT_MARK_NTCREATESECTION, 7, 7, 0, 0, 0 },
    { "win/mem/section/map", "ntdll.dll", "NtMapViewOfSection", EXE_HOST_IAT_MARK_NTMAPVIEWOFSECTION, 10, 10, 0, 0, 0 },
    { "win/mem/section/unmap", "ntdll.dll", "NtUnmapViewOfSection", EXE_HOST_IAT_MARK_NTUNMAPVIEWOFSECTION, 2, 2, 0, 0, 0 },
    { "win/thread/spawn", "ntdll.dll", "NtCreateThreadEx", EXE_HOST_IAT_MARK_NTCREATETHREADEX, 11, 11, 0, 0, 0 },
    { "win/fs/open", "ntdll.dll", "NtCreateFile", EXE_HOST_IAT_MARK_NTCREATEFILE, 11, 11, 0, 0, 0 },
    { "win/fs/read", "ntdll.dll", "NtReadFile", EXE_HOST_IAT_MARK_NTREADFILE, 9, 9, 0, 0, 0 },
    { "win/fs/write", "ntdll.dll", "NtWriteFile", EXE_PORTAL_IAT_MARK_NTWRITEFILE, 9, 9, 0, 0, 0 },
    { "win/disk/open", "ntdll.dll", "NtOpenFile", EXE_HOST_IAT_MARK_NTOPENFILE, 6, 6, 0, 0, 0 },
    { "win/disk/query/file", "ntdll.dll", "NtQueryInformationFile", EXE_HOST_IAT_MARK_NTQUERYINFORMATIONFILE, 5, 5, 0, 0, 0 },
    { "win/disk/ioctl", "ntdll.dll", "NtDeviceIoControlFile", EXE_HOST_IAT_MARK_NTDEVICEIOCONTROLFILE, 10, 10, 0, 0, 0 },
    { "win/sync/event", "ntdll.dll", "NtCreateEvent", EXE_HOST_IAT_MARK_NTCREATEEVENT, 5, 5, 0, 0, 0 },
    { "win/sync/wait/one", "ntdll.dll", "NtWaitForSingleObject", EXE_HOST_IAT_MARK_NTWAITFORSINGLEOBJECT, 3, 3, 0, 0, 0 },
    { "win/signal/set", "ntdll.dll", "NtSetEvent", EXE_HOST_IAT_MARK_NTSETEVENT, 2, 2, 0, 0, 0 },
    { "win/signal/reset", "ntdll.dll", "NtResetEvent", EXE_HOST_IAT_MARK_NTRESETEVENT, 2, 2, 0, 0, 0 },
    { "win/signal/wait/all", "ntdll.dll", "NtWaitForMultipleObjects", EXE_HOST_IAT_MARK_NTWAITFORMULTIPLEOBJECTS, 5, 5, 0, 0, 0 },
    { "win/signal/and/wait", "ntdll.dll", "NtSignalAndWaitForSingleObject", EXE_HOST_IAT_MARK_NTSIGNALANDWAIT, 4, 4, 0, 0, 0 },
    { "win/time/sleep", "ntdll.dll", "NtDelayExecution", EXE_HOST_IAT_MARK_NTDELAYEXECUTION, 2, 2, 0, 0, 0 },
    { "win/io/completion/remove", "ntdll.dll", "NtRemoveIoCompletion", EXE_HOST_IAT_MARK_NTREMOVEIOCOMPLETION, 5, 5, 0, 0, 0 },
    { "win/proc/open", "ntdll.dll", "NtOpenProcess", EXE_HOST_IAT_MARK_NTOPENPROCESS, 4, 4, 0, 0, 0 },
    { "win/proc/query/info", "ntdll.dll", "NtQueryInformationProcess", EXE_HOST_IAT_MARK_NTQUERYINFORMATIONPROCESS, 5, 5, 0, 0, 0 },
    { "win/proc/create/user", "ntdll.dll", "NtCreateUserProcess", EXE_HOST_IAT_MARK_NTCREATEUSERPROCESS, 11, 11, 0, 0, 0 },
    { "win/proc/exit", "ntdll.dll", "NtTerminateProcess", EXE_PORTAL_IAT_MARK_NTTERMINATEPROCESS, 1, 2, 1, 0, 0 },
    { "win/sys/info/query", "ntdll.dll", "NtQuerySystemInformation", EXE_HOST_IAT_MARK_NTQUERYSYSTEMINFORMATION, 4, 4, 0, 0, 0 },
    { "win/sys/version", "ntdll.dll", "RtlGetVersion", EXE_HOST_IAT_MARK_RTLGETVERSION, 1, 1, 0, 0, 0 },
    { "win/RegisterClassA", "user32.dll", "RegisterClassA", EXE_HOST_IAT_MARK_REGISTERCLASSA, 1, 1, 0, 1, 0 },
    { "win/CreateWindowExA", "user32.dll", "CreateWindowExA", EXE_HOST_IAT_MARK_CREATEWINDOWEXA, 12, 12, 0, 1, 0 },
    { "win/DefWindowProcA", "user32.dll", "DefWindowProcA", EXE_HOST_IAT_MARK_DEFWINDOWPROCA, 4, 4, 0, 1, 0 },
    { "win/ShowWindow", "user32.dll", "ShowWindow", EXE_HOST_IAT_MARK_SHOWWINDOW, 2, 2, 0, 1, 0 },
    { "win/UpdateWindow", "user32.dll", "UpdateWindow", EXE_HOST_IAT_MARK_UPDATEWINDOW, 1, 1, 0, 1, 0 },
    { "win/GetMessageA", "user32.dll", "GetMessageA", EXE_HOST_IAT_MARK_GETMESSAGEA, 4, 4, 0, 1, 0 },
    { "win/TranslateMessage", "user32.dll", "TranslateMessage", EXE_HOST_IAT_MARK_TRANSLATEMESSAGE, 1, 1, 0, 1, 0 },
    { "win/DispatchMessageA", "user32.dll", "DispatchMessageA", EXE_HOST_IAT_MARK_DISPATCHMESSAGEA, 1, 1, 0, 1, 0 },
    { "win/PostQuitMessage", "user32.dll", "PostQuitMessage", EXE_HOST_IAT_MARK_POSTQUITMESSAGE, 1, 1, 0, 1, 0 },
    { "win/LoadCursorA", "user32.dll", "LoadCursorA", EXE_HOST_IAT_MARK_LOADCURSORA, 2, 2, 0, 1, 0 },
    { "win/SetTimer", "user32.dll", "SetTimer", EXE_HOST_IAT_MARK_SETTIMER, 4, 4, 0, 1, 0 },
    { "win/KillTimer", "user32.dll", "KillTimer", EXE_HOST_IAT_MARK_KILLTIMER, 2, 2, 0, 1, 0 },
    { "win/SetWindowTextA", "user32.dll", "SetWindowTextA", EXE_HOST_IAT_MARK_SETWINDOWTEXTA, 2, 2, 0, 1, 0 },
    { "win/MessageBoxA", "user32.dll", "MessageBoxA", EXE_HOST_IAT_MARK_MESSAGEBOXA, 4, 4, 0, 1, 0 },
    { "win/RegisterHotKey", "user32.dll", "RegisterHotKey", EXE_HOST_IAT_MARK_REGISTERHOTKEY, 4, 4, 0, 1, 0 },
    { "win/UnregisterHotKey", "user32.dll", "UnregisterHotKey", EXE_HOST_IAT_MARK_UNREGISTERHOTKEY, 2, 2, 0, 1, 0 },
    { "win/GetCursorPos", "user32.dll", "GetCursorPos", EXE_HOST_IAT_MARK_GETCURSORPOS, 1, 1, 0, 1, 0 },
    { "win/SetWindowPos", "user32.dll", "SetWindowPos", EXE_HOST_IAT_MARK_SETWINDOWPOS, 7, 7, 0, 1, 0 },
    { "win/SetForegroundWindow", "user32.dll", "SetForegroundWindow", EXE_HOST_IAT_MARK_SETFOREGROUNDWINDOW, 1, 1, 0, 1, 0 },
    { "win/BringWindowToTop", "user32.dll", "BringWindowToTop", EXE_HOST_IAT_MARK_BRINGWINDOWTOTOP, 1, 1, 0, 1, 0 },
    { "win/GetSystemMetrics", "user32.dll", "GetSystemMetrics", EXE_HOST_IAT_MARK_GETSYSTEMMETRICS, 1, 1, 0, 1, 0 }
};

static const ExeHostCallSpec g_exe_direct_imports[] = {
    { "NtAllocateVirtualMemory", "ntdll.dll", "NtAllocateVirtualMemory", EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORY, 0, 16, 0, 0, 0 },
    { "NtAllocateVirtualMemoryEx", "ntdll.dll", "NtAllocateVirtualMemoryEx", EXE_HOST_IAT_MARK_NTALLOCATEVIRTUALMEMORYEX, 0, 16, 0, 0, 0 },
    { "NtFreeVirtualMemory", "ntdll.dll", "NtFreeVirtualMemory", EXE_HOST_IAT_MARK_NTFREEVIRTUALMEMORY, 0, 16, 0, 0, 0 },
    { "NtProtectVirtualMemory", "ntdll.dll", "NtProtectVirtualMemory", EXE_HOST_IAT_MARK_NTPROTECTVIRTUALMEMORY, 0, 16, 0, 0, 0 },
    { "NtQueryVirtualMemory", "ntdll.dll", "NtQueryVirtualMemory", EXE_HOST_IAT_MARK_NTQUERYVIRTUALMEMORY, 0, 16, 0, 0, 0 },
    { "NtLockVirtualMemory", "ntdll.dll", "NtLockVirtualMemory", EXE_HOST_IAT_MARK_NTLOCKVIRTUALMEMORY, 0, 16, 0, 0, 0 },
    { "NtUnlockVirtualMemory", "ntdll.dll", "NtUnlockVirtualMemory", EXE_HOST_IAT_MARK_NTUNLOCKVIRTUALMEMORY, 0, 16, 0, 0, 0 },
    { "NtCreateThreadEx", "ntdll.dll", "NtCreateThreadEx", EXE_HOST_IAT_MARK_NTCREATETHREADEX, 0, 16, 0, 0, 0 },
    { "NtCreateFile", "ntdll.dll", "NtCreateFile", EXE_HOST_IAT_MARK_NTCREATEFILE, 0, 16, 0, 0, 0 },
    { "NtOpenFile", "ntdll.dll", "NtOpenFile", EXE_HOST_IAT_MARK_NTOPENFILE, 0, 16, 0, 0, 0 },
    { "NtReadFile", "ntdll.dll", "NtReadFile", EXE_HOST_IAT_MARK_NTREADFILE, 0, 16, 0, 0, 0 },
    { "NtWriteFile", "ntdll.dll", "NtWriteFile", EXE_PORTAL_IAT_MARK_NTWRITEFILE, 0, 16, 0, 0, 0 },
    { "NtCreateEvent", "ntdll.dll", "NtCreateEvent", EXE_HOST_IAT_MARK_NTCREATEEVENT, 0, 16, 0, 0, 0 },
    { "NtSetEvent", "ntdll.dll", "NtSetEvent", EXE_HOST_IAT_MARK_NTSETEVENT, 0, 16, 0, 0, 0 },
    { "NtResetEvent", "ntdll.dll", "NtResetEvent", EXE_HOST_IAT_MARK_NTRESETEVENT, 0, 16, 0, 0, 0 },
    { "NtWaitForSingleObject", "ntdll.dll", "NtWaitForSingleObject", EXE_HOST_IAT_MARK_NTWAITFORSINGLEOBJECT, 0, 16, 0, 0, 0 },
    { "NtWaitForMultipleObjects", "ntdll.dll", "NtWaitForMultipleObjects", EXE_HOST_IAT_MARK_NTWAITFORMULTIPLEOBJECTS, 0, 16, 0, 0, 0 },
    { "NtSignalAndWaitForSingleObject", "ntdll.dll", "NtSignalAndWaitForSingleObject", EXE_HOST_IAT_MARK_NTSIGNALANDWAIT, 0, 16, 0, 0, 0 },
    { "NtDelayExecution", "ntdll.dll", "NtDelayExecution", EXE_HOST_IAT_MARK_NTDELAYEXECUTION, 0, 16, 0, 0, 0 },
    { "NtRemoveIoCompletion", "ntdll.dll", "NtRemoveIoCompletion", EXE_HOST_IAT_MARK_NTREMOVEIOCOMPLETION, 0, 16, 0, 0, 0 },
    { "NtOpenProcess", "ntdll.dll", "NtOpenProcess", EXE_HOST_IAT_MARK_NTOPENPROCESS, 0, 16, 0, 0, 0 },
    { "NtQueryInformationProcess", "ntdll.dll", "NtQueryInformationProcess", EXE_HOST_IAT_MARK_NTQUERYINFORMATIONPROCESS, 0, 16, 0, 0, 0 },
    { "NtQuerySystemInformation", "ntdll.dll", "NtQuerySystemInformation", EXE_HOST_IAT_MARK_NTQUERYSYSTEMINFORMATION, 0, 16, 0, 0, 0 },
    { "RtlGetVersion", "ntdll.dll", "RtlGetVersion", EXE_HOST_IAT_MARK_RTLGETVERSION, 0, 16, 0, 0, 0 },
    { "NtCreateSection", "ntdll.dll", "NtCreateSection", EXE_HOST_IAT_MARK_NTCREATESECTION, 0, 16, 0, 0, 0 },
    { "NtMapViewOfSection", "ntdll.dll", "NtMapViewOfSection", EXE_HOST_IAT_MARK_NTMAPVIEWOFSECTION, 0, 16, 0, 0, 0 },
    { "NtUnmapViewOfSection", "ntdll.dll", "NtUnmapViewOfSection", EXE_HOST_IAT_MARK_NTUNMAPVIEWOFSECTION, 0, 16, 0, 0, 0 },
    { "NtQueryInformationFile", "ntdll.dll", "NtQueryInformationFile", EXE_HOST_IAT_MARK_NTQUERYINFORMATIONFILE, 0, 16, 0, 0, 0 },
    { "NtDeviceIoControlFile", "ntdll.dll", "NtDeviceIoControlFile", EXE_HOST_IAT_MARK_NTDEVICEIOCONTROLFILE, 0, 16, 0, 0, 0 },
    { "NtCreateUserProcess", "ntdll.dll", "NtCreateUserProcess", EXE_HOST_IAT_MARK_NTCREATEUSERPROCESS, 0, 16, 0, 0, 0 },
    { "NtTerminateProcess", "ntdll.dll", "NtTerminateProcess", EXE_PORTAL_IAT_MARK_NTTERMINATEPROCESS, 0, 16, 0, 0, 0 },
    { "LdrLoadDll", "ntdll.dll", "LdrLoadDll", EXE_HOST_IAT_MARK_LDRLOADDLL, 0, 16, 0, 0, 0 },
    { "LdrGetProcedureAddress", "ntdll.dll", "LdrGetProcedureAddress", EXE_HOST_IAT_MARK_LDRGETPROCEDUREADDRESS, 0, 16, 0, 0, 0 },
    { "RtlInitUnicodeString", "ntdll.dll", "RtlInitUnicodeString", EXE_HOST_IAT_MARK_RTLINITUNICODESTRING, 0, 16, 0, 0, 0 },
    { "RegisterClassA", "user32.dll", "RegisterClassA", EXE_HOST_IAT_MARK_REGISTERCLASSA, 0, 16, 0, 1, 0 },
    { "CreateWindowExA", "user32.dll", "CreateWindowExA", EXE_HOST_IAT_MARK_CREATEWINDOWEXA, 0, 16, 0, 1, 0 },
    { "DefWindowProcA", "user32.dll", "DefWindowProcA", EXE_HOST_IAT_MARK_DEFWINDOWPROCA, 0, 16, 0, 1, 0 },
    { "ShowWindow", "user32.dll", "ShowWindow", EXE_HOST_IAT_MARK_SHOWWINDOW, 0, 16, 0, 1, 0 },
    { "UpdateWindow", "user32.dll", "UpdateWindow", EXE_HOST_IAT_MARK_UPDATEWINDOW, 0, 16, 0, 1, 0 },
    { "GetMessageA", "user32.dll", "GetMessageA", EXE_HOST_IAT_MARK_GETMESSAGEA, 0, 16, 0, 1, 0 },
    { "TranslateMessage", "user32.dll", "TranslateMessage", EXE_HOST_IAT_MARK_TRANSLATEMESSAGE, 0, 16, 0, 1, 0 },
    { "DispatchMessageA", "user32.dll", "DispatchMessageA", EXE_HOST_IAT_MARK_DISPATCHMESSAGEA, 0, 16, 0, 1, 0 },
    { "PostQuitMessage", "user32.dll", "PostQuitMessage", EXE_HOST_IAT_MARK_POSTQUITMESSAGE, 0, 16, 0, 1, 0 },
    { "LoadCursorA", "user32.dll", "LoadCursorA", EXE_HOST_IAT_MARK_LOADCURSORA, 0, 16, 0, 1, 0 },
    { "SetTimer", "user32.dll", "SetTimer", EXE_HOST_IAT_MARK_SETTIMER, 0, 16, 0, 1, 0 },
    { "KillTimer", "user32.dll", "KillTimer", EXE_HOST_IAT_MARK_KILLTIMER, 0, 16, 0, 1, 0 },
    { "SetWindowTextA", "user32.dll", "SetWindowTextA", EXE_HOST_IAT_MARK_SETWINDOWTEXTA, 0, 16, 0, 1, 0 },
    { "MessageBoxA", "user32.dll", "MessageBoxA", EXE_HOST_IAT_MARK_MESSAGEBOXA, 0, 16, 0, 1, 0 },
    { "RegisterHotKey", "user32.dll", "RegisterHotKey", EXE_HOST_IAT_MARK_REGISTERHOTKEY, 0, 16, 0, 1, 0 },
    { "UnregisterHotKey", "user32.dll", "UnregisterHotKey", EXE_HOST_IAT_MARK_UNREGISTERHOTKEY, 0, 16, 0, 1, 0 },
    { "GetCursorPos", "user32.dll", "GetCursorPos", EXE_HOST_IAT_MARK_GETCURSORPOS, 0, 16, 0, 1, 0 },
    { "SetWindowPos", "user32.dll", "SetWindowPos", EXE_HOST_IAT_MARK_SETWINDOWPOS, 0, 16, 0, 1, 0 },
    { "SetForegroundWindow", "user32.dll", "SetForegroundWindow", EXE_HOST_IAT_MARK_SETFOREGROUNDWINDOW, 0, 16, 0, 1, 0 },
    { "BringWindowToTop", "user32.dll", "BringWindowToTop", EXE_HOST_IAT_MARK_BRINGWINDOWTOTOP, 0, 16, 0, 1, 0 },
    { "GetSystemMetrics", "user32.dll", "GetSystemMetrics", EXE_HOST_IAT_MARK_GETSYSTEMMETRICS, 0, 16, 0, 1, 0 }
};

static int mc_ast_literal_is_string(const ASTNode *expr) {
    return expr && expr->type == AST_LITERAL &&
           !expr->data.literal.is_float &&
           expr->data.literal.is_string &&
           expr->data.literal.value.str_value != NULL;
}

static int mc_build_win_module_filename(const char *module_name, char *out, size_t out_sz) {
    size_t len;
    size_t i;
    if (!module_name || !out || out_sz == 0) return -1;
    len = strlen(module_name);
    if (len == 0) return -1;
    if (strstr(module_name, ".dll") || strstr(module_name, ".DLL")) {
        if (len + 1 > out_sz) return -1;
        memcpy(out, module_name, len + 1);
        for (i = 0; i < len; ++i) {
            if (out[i] == '/') out[i] = '_';
        }
        return 0;
    }
    if (len + 5 > out_sz) return -1;
    memcpy(out, module_name, len);
    for (i = 0; i < len; ++i) {
        if (out[i] == '/') out[i] = '_';
    }
    memcpy(out + len, ".dll", 5);
    return 0;
}

static int mc_resolve_win_block_host_call(const char *callee_name,
                                          char *module_out,
                                          size_t module_out_sz,
                                          char *host_out,
                                          size_t host_out_sz) {
    const char *slash;
    size_t module_len;
    size_t host_len;
    if (!callee_name || !module_out || !host_out) return -1;

    slash = strrchr(callee_name, '/');
    if (slash) {
        module_len = (size_t)(slash - callee_name);
        host_len = strlen(slash + 1);
        if (module_len == 0 || host_len == 0 || module_len + 1 > 128 || host_len + 1 > host_out_sz) return -1;
        {
            char module_name[128];
            memcpy(module_name, callee_name, module_len);
            module_name[module_len] = '\0';
            if (mc_build_win_module_filename(module_name, module_out, module_out_sz) != 0) return -1;
        }
        memcpy(host_out, slash + 1, host_len + 1);
        return 0;
    }

    if (strncmp(callee_name, "Nt", 2) == 0 ||
        strncmp(callee_name, "Rtl", 3) == 0 ||
        strncmp(callee_name, "Ldr", 3) == 0) {
        if (mc_build_win_module_filename("ntdll", module_out, module_out_sz) != 0) return -1;
        if (strlen(callee_name) + 1 > host_out_sz) return -1;
        strcpy(host_out, callee_name);
        return 0;
    }
    return -1;
}

static const ExePortalImportSpec *mc_find_exe_portal_import_by_name(const char *nt_name) {
    size_t i;
    if (!nt_name) return NULL;
    for (i = 0; i < sizeof(g_exe_portal_imports) / sizeof(g_exe_portal_imports[0]); i++) {
        if (strcmp(g_exe_portal_imports[i].nt_name, nt_name) == 0) {
            return &g_exe_portal_imports[i];
        }
    }
    return NULL;
}

static const ExeHostCallSpec *mc_find_exe_host_call(const McCtx *ctx, const char *callee_name) {
    size_t i;
    static ExeHostCallSpec direct_call;
    static char module_name[128];
    static char host_name[128];

    if (!ctx || !callee_name) return NULL;

    for (i = 0; i < sizeof(g_exe_host_aliases) / sizeof(g_exe_host_aliases[0]); i++) {
        if (strcmp(g_exe_host_aliases[i].semantic_name, callee_name) == 0) {
            return &g_exe_host_aliases[i];
        }
    }

    if (ctx->in_win_block && mc_resolve_win_block_host_call(callee_name,
                                                            module_name,
                                                            sizeof(module_name),
                                                            host_name,
                                                            sizeof(host_name)) == 0) {
        for (i = 0; i < sizeof(g_exe_direct_imports) / sizeof(g_exe_direct_imports[0]); i++) {
            if (strcmp(g_exe_direct_imports[i].semantic_name, host_name) == 0 &&
                strcmp(g_exe_direct_imports[i].dll_name, module_name) == 0) {
                direct_call = g_exe_direct_imports[i];
                direct_call.semantic_name = callee_name;
                return &direct_call;
            }
        }
        direct_call.semantic_name = callee_name;
        direct_call.dll_name = module_name;
        direct_call.host_name = host_name;
        direct_call.iat_marker = 0U;
        direct_call.min_args = 0;
        direct_call.max_args = 16;
        direct_call.implicit_current_process = 0;
        direct_call.gui_call = 0;
        direct_call.dynamic_resolution = 1;
        return &direct_call;
    }
    return NULL;
}

#define WSYS_IAT_MARK_DBGPRINT               0x77570001U
#define WSYS_IAT_MARK_EXALLOCATEPOOLWITHTAG  0x77570002U
#define WSYS_IAT_MARK_EXFREEPOOLWITHTAG      0x77570003U
#define WSYS_IAT_MARK_IOCREATEDEVICE         0x77570004U
#define WSYS_IAT_MARK_IOCREATESYMBOLICLINK   0x77570005U
#define WSYS_IAT_MARK_IODELETEDEVICE         0x77570006U
#define WSYS_IAT_MARK_IODELETESYMBOLICLINK   0x77570007U
#define WSYS_IAT_MARK_IOCOMPLETEREQUEST      0x77570008U
#define WSYS_IAT_MARK_RTLINITUNICODESTRING   0x77570009U
#define WSYS_IAT_MARK_KEDELAYEXECUTIONTHREAD    0x7757000AU
#define WSYS_IAT_MARK_MMGETSYSTEMROUTINEADDRESS 0x7757000BU

static const ExeHostCallSpec g_wsys_host_aliases[] = {
    { "ntoskrnl/DbgPrint", "ntoskrnl.exe", "DbgPrint", WSYS_IAT_MARK_DBGPRINT, 1, 16, 0, 0, 0 },
    { "ntoskrnl/ExAllocatePoolWithTag", "ntoskrnl.exe", "ExAllocatePoolWithTag", WSYS_IAT_MARK_EXALLOCATEPOOLWITHTAG, 3, 3, 0, 0, 0 },
    { "ntoskrnl/ExFreePoolWithTag", "ntoskrnl.exe", "ExFreePoolWithTag", WSYS_IAT_MARK_EXFREEPOOLWITHTAG, 2, 2, 0, 0, 0 },
    { "ntoskrnl/IoCreateDevice", "ntoskrnl.exe", "IoCreateDevice", WSYS_IAT_MARK_IOCREATEDEVICE, 7, 7, 0, 0, 0 },
    { "ntoskrnl/IoCreateSymbolicLink", "ntoskrnl.exe", "IoCreateSymbolicLink", WSYS_IAT_MARK_IOCREATESYMBOLICLINK, 2, 2, 0, 0, 0 },
    { "ntoskrnl/IoDeleteDevice", "ntoskrnl.exe", "IoDeleteDevice", WSYS_IAT_MARK_IODELETEDEVICE, 1, 1, 0, 0, 0 },
    { "ntoskrnl/IoDeleteSymbolicLink", "ntoskrnl.exe", "IoDeleteSymbolicLink", WSYS_IAT_MARK_IODELETESYMBOLICLINK, 1, 1, 0, 0, 0 },
    { "ntoskrnl/IoCompleteRequest", "ntoskrnl.exe", "IoCompleteRequest", WSYS_IAT_MARK_IOCOMPLETEREQUEST, 2, 2, 0, 0, 0 },
    { "ntoskrnl/RtlInitUnicodeString", "ntoskrnl.exe", "RtlInitUnicodeString", WSYS_IAT_MARK_RTLINITUNICODESTRING, 2, 2, 0, 0, 0 },
    { "ntoskrnl/KeDelayExecutionThread", "ntoskrnl.exe", "KeDelayExecutionThread", WSYS_IAT_MARK_KEDELAYEXECUTIONTHREAD, 3, 3, 0, 0, 0 },
    { "ntoskrnl/MmGetSystemRoutineAddress", "ntoskrnl.exe", "MmGetSystemRoutineAddress", WSYS_IAT_MARK_MMGETSYSTEMROUTINEADDRESS, 1, 1, 0, 0, 0 }
};

static const ExeHostCallSpec *mc_find_wsys_host_call(const McCtx *ctx, const char *callee_name) {
    size_t i;
    static ExeHostCallSpec custom_call;
    static char module_name[128];
    static char host_name[128];
    if (!ctx || !callee_name) return NULL;

    for (i = 0; i < sizeof(g_wsys_host_aliases) / sizeof(g_wsys_host_aliases[0]); i++) {
        if (strcmp(g_wsys_host_aliases[i].semantic_name, callee_name) == 0) {
            return &g_wsys_host_aliases[i];
        }
        if (strncmp(callee_name, "sys/", 4) == 0 &&
            strcmp(g_wsys_host_aliases[i].host_name, callee_name + 4) == 0) {
            return &g_wsys_host_aliases[i];
        }
        /* 工业级修复：支持直接使用 API 名称调用（例如 "IoDeleteDevice" 而非 "ntoskrnl/IoDeleteDevice"），彻底消灭由于未命中导致的裸 BL 0死循环 */
        if (strcmp(g_wsys_host_aliases[i].host_name, callee_name) == 0) {
            return &g_wsys_host_aliases[i];
        }
    }

    if (ctx->in_sys_block) {
        const char *slash = strrchr(callee_name, '/');
        if (slash) {
            size_t module_len = (size_t)(slash - callee_name);
            size_t host_len = strlen(slash + 1);
            if (module_len > 0 && host_len > 0 && module_len < 128 && host_len < 128) {
                char raw_mod[128];
                memcpy(raw_mod, callee_name, module_len);
                raw_mod[module_len] = '\0';
                
                if (strcmp(raw_mod, "sys") == 0) {
                    strcpy(module_name, "ntoskrnl.exe");
                } else {
                    snprintf(module_name, sizeof(module_name), "%s", raw_mod);
                    for (size_t k = 0; module_name[k]; k++) {
                        module_name[k] = tolower((unsigned char)module_name[k]);
                    }
                    if (!strstr(module_name, ".exe") && !strstr(module_name, ".sys")) {
                        strcat(module_name, ".exe");
                    }
                }
                strcpy(host_name, slash + 1);
                
                for (i = 0; i < sizeof(g_wsys_host_aliases) / sizeof(g_wsys_host_aliases[0]); i++) {
                    if (strcmp(g_wsys_host_aliases[i].host_name, host_name) == 0 &&
                        strcmp(g_wsys_host_aliases[i].dll_name, module_name) == 0) {
                        return &g_wsys_host_aliases[i];
                    }
                }
                
                uint32_t marker = 0x77000000u | (calculate_crc32((const uint8_t*)host_name, host_len) & 0x00FFFFFFu);
                
                custom_call.semantic_name = callee_name;
                custom_call.dll_name = module_name;
                custom_call.host_name = host_name;
                custom_call.iat_marker = marker;
                custom_call.min_args = 0;
                custom_call.max_args = 16;
                custom_call.implicit_current_process = 0;
                custom_call.gui_call = 0;
                /* 工业级特性注入：内核模式 API 动态解析映射开启，交由 MmGetSystemRoutineAddress 实现万能解析 */
                custom_call.dynamic_resolution = 1;
                return &custom_call;
            }
        }
    }
    return NULL;
}

static int mc_a64_reg_id_from_name(const char *name);

static McPrintMode mc_select_print_mode(const McCtx *ctx) {
    if (!ctx) return MC_PRINT_MODE_SYSCALL;
    /* UEFI/PE targets must never emit syscall-based print stubs. */
    if (ctx->target_format == FORMAT_EXE) return MC_PRINT_MODE_EXE_PORTAL;
    if (ctx->target_format == FORMAT_WSYS) return MC_PRINT_MODE_WSYS_DBGPRINT;
    if (ctx->target_format == MC_TF_MACOS) return MC_PRINT_MODE_DARWIN;
    if (ctx->target_format == MC_TF_AECB && ctx->runtime && ctx->runtime->abi) {
        if (ctx->runtime->abi->write.kind == AETHEL_ABI_RUNTIME_SYSCALL)
            return MC_PRINT_MODE_ABI_SYSCALL;
        if (ctx->runtime->abi->write.kind == AETHEL_ABI_RUNTIME_CALL)
            return MC_PRINT_MODE_DARWIN;
    }
    if (ctx->target_format == 4 || ctx->target_format == 7) return MC_PRINT_MODE_UEFI;
    if (ctx->current_func_is_efi) return MC_PRINT_MODE_UEFI;
    /* ROM firmware uses raw hardware output (VGA/COM) */
    if (ctx->target_format == 8) return MC_PRINT_MODE_RAW;
    /* RAW print is only for flat machine code BIN. */
    if (ctx->target_format == 6) return MC_PRINT_MODE_RAW;
    return MC_PRINT_MODE_SYSCALL;
}

static int mc_emit_mov_esi_imm32(McCtx *ctx, uint32_t imm) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        uint64_t uv = imm;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_movz(2, (uint16_t)(uv & 0xFFFFu), 0)) != 0) return -1;
        if ((uv >> 16) != 0) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_movk(2, (uint16_t)((uv >> 16) & 0xFFFFu), 16)) != 0) return -1;
        }
        return 0;
    }
    if (mc_emit_u8(&ctx->code, 0xBE) != 0) return -1;
    return mc_emit_u32(&ctx->code, imm);
}

static int mc_emit_mov_rdi_rax(McCtx *ctx) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        return mc_emit_a64_move_reg(ctx, 1, 0);
    }
    /* 支持 16 位 (AX -> DI) 和 32 位 (EAX -> EDI) */
    if (ctx->machine_bits == 16 || ctx->machine_bits == 32) {
        return (mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xC7)) ? -1 : 0;
    }
    /* 64 位 (RAX -> RDI) */
    return (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xC7)) ? -1 : 0;
}

static int mc_emit_mov_rdx_rax(McCtx *ctx) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        return mc_emit_a64_move_reg(ctx, 2, 0);
    }
    if (ctx->machine_bits == 16 || ctx->machine_bits == 32) {
        return (mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xC2)) ? -1 : 0;
    }
    return (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xC2)) ? -1 : 0;
}

static int mc_emit_strlen_rdi_to_rsi(McCtx *ctx) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        return -1;
    }
    if (ctx->machine_bits == 16) {
        /* mov si, di */
        if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xFE) != 0) return -1;
        /* xor dx, dx */
        if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1;
        /* loop: cmp byte [si], 0 */
        if (mc_emit_u8(&ctx->code, 0x80) != 0 || mc_emit_u8(&ctx->code, 0x3C) != 0 || mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
        /* jz done (+4) */
        if (mc_emit_u8(&ctx->code, 0x74) != 0 || mc_emit_u8(&ctx->code, 0x04) != 0) return -1;
        /* inc si */
        if (mc_emit_u8(&ctx->code, 0x46) != 0) return -1;
        /* inc dx */
        if (mc_emit_u8(&ctx->code, 0x42) != 0) return -1;
        /* jmp loop (-9 = 0xF7) */
        if (mc_emit_u8(&ctx->code, 0xEB) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0) return -1;
        /* done: mov si, dx */
        if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xD6) != 0) return -1;
        return 0;
    } else {
        /* 32/64 bit */
        if (ctx->machine_bits == 64 && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xFE) != 0) return -1; /* mov esi, edi */
        
        if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1; /* xor edx, edx */
        
        /* loop: cmp byte [esi], 0 */
        if (mc_emit_u8(&ctx->code, 0x80) != 0 || mc_emit_u8(&ctx->code, 0x3E) != 0 || mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
        /* jz done (+8) */
        if (mc_emit_u8(&ctx->code, 0x74) != 0 || mc_emit_u8(&ctx->code, 0x08) != 0) return -1;
        
        if (ctx->machine_bits == 64 && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xC6) != 0) return -1; /* inc esi */
        
        if (ctx->machine_bits == 64 && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* inc rdx */
        
        /* jmp loop (-13 = 0xF3) */
        if (mc_emit_u8(&ctx->code, 0xEB) != 0 || mc_emit_u8(&ctx->code, 0xF3) != 0) return -1;
        
        /* done: mov esi, edx */
        if (ctx->machine_bits == 64 && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xD6) != 0) return -1;
        return 0;
    }
}

static int mc_emit_load_rsi_from_stack(McCtx *ctx, int32_t stack_offset) {
    if (!ctx || !mc_is_x64(ctx) || stack_offset >= 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
    if (stack_offset >= -128) {
        if (mc_emit_u8(&ctx->code, 0x75) != 0) return -1; /* mov rsi, [rbp+disp8] */
        return mc_emit_u8(&ctx->code, (uint8_t)stack_offset);
    }
    if (mc_emit_u8(&ctx->code, 0xB5) != 0) return -1; /* mov rsi, [rbp+disp32] */
    return mc_emit_u32(&ctx->code, (uint32_t)stack_offset);
}

static int mc_emit_syscall_print_call(McCtx *ctx) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        if (mc_emit_mov_acc_imm(ctx, 1) != 0) return -1;
        if (mc_emit_a64_move_reg(ctx, 0, 0) != 0) return -1;
        if (mc_emit_mov_acc_imm(ctx, 64) != 0) return -1;
        if (mc_emit_a64_move_reg(ctx, 8, 0) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, A64_INSN_SVC_0);
    }
    /* ========================================================================
     * AethelOS ICC 调用（八字符立即数 + 四寄存器矩阵），替代 Unix 整型系统调用号
     *
     * 旧实现发 `mov eax, 1; syscall` —— 一个**整型系统调用号**。AethelOS 明令废除整型号
     * （`AethelOS内核直接调用规范设计-总.md` §一："API 即 64 位立即数"），并且
     * `SYS_PRINT = 1` 从来只是占位值，内核里没有任何一处接受它。
     *
     * 调用点的既有约定（本函数入口状态）：RDI = 文本虚址，RSI = 文本长度。
     * 设计对 `Sys/AudW`（#175）的约定是：RAX = EightCC、RDI = 日志严重级别、
     * RSI = 日志切片跨度、RDX = 日志文本虚址、R8 = 事件纪元。于是本函数把
     * (地址, 长度) 从 (RDI, RSI) 重排到 (RDX, RSI)，再把严重级别与纪元清零：
     *
     *   48 89 FA           mov rdx, rdi      ; 文本虚址 → RDX（必须在清 RDI 之前）
     *   89 F6              mov esi, esi      ; 长度零扩展 → 切片跨度
     *   31 FF              xor edi, edi      ; 严重级别 = 0（info）
     *   4D 31 C0           xor r8d, r8d      ; 事件纪元 = 0
     *   48 B8 <imm64>      mov rax, "Sys/AudW"
     *   0F 05              syscall
     *
     * 这是普通 EightCC 调用点；ICCFSH 由源码显式选择，不由装载器覆写。
     * ======================================================================== */
    if (ctx->machine_bits == 16 || ctx->machine_bits == 32) {
        /* 非 AethelOS 目标（16/32 位平面二进制）保留旧的整型号路径：ICC 矩阵是
         * x86-64 的约定，不能在这两种位宽上冒充。 */
        if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1;
        if (mc_emit_u32(&ctx->code, 1) != 0) return -1;
        return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0x05)) ? -1 : 0;
    }

    /* mov rdx, rdi（48 89 FA） */
    if (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xFA)) return -1;
    /* mov esi, esi（89 F6） */
    if (mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xF6)) return -1;
    /* xor edi, edi（31 FF） */
    if (mc_emit_u8(&ctx->code, 0x31) || mc_emit_u8(&ctx->code, 0xFF)) return -1;
    /* xor r8d, r8d（4D 31 C0） */
    if (mc_emit_u8(&ctx->code, 0x4D) || mc_emit_u8(&ctx->code, 0x31) || mc_emit_u8(&ctx->code, 0xC0)) return -1;
    /* mov rax, imm64 = "Sys/AudW"（小端折叠，与 eightcc/eightcc.tsv 第 175 项逐位一致） */
    if (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0xB8)) return -1;
    if (mc_emit_u32(&ctx->code, (uint32_t)0x2F737953u) != 0) return -1;   /* "Sys/" */
    if (mc_emit_u32(&ctx->code, (uint32_t)0x57647541u) != 0) return -1;   /* "AudW" */
    return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0x05)) ? -1 : 0;
}

static int mc_emit_inline_blob_and_lea_reg(McCtx *ctx, const uint8_t *blob, size_t blob_len, int dst_reg_low3) {
    size_t lea_disp_off;
    size_t jmp_disp_off;
    size_t data_start;
    size_t data_end;
    uint8_t modrm;
    int64_t lea_disp;
    int64_t jmp_disp;
    if (!ctx || !blob || blob_len == 0 || !mc_is_x64(ctx)) return -1;
    if (dst_reg_low3 < 0 || dst_reg_low3 > 7) return -1;
    if (blob_len > 0x7FFFFFFFul) return -1;

    modrm = (uint8_t)(0x05 | ((dst_reg_low3 & 0x7) << 3));
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 || mc_emit_u8(&ctx->code, modrm) != 0) return -1;
    lea_disp_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0xE9) != 0) return -1;
    jmp_disp_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;

    data_start = ctx->code.size;
    if (mc_reserve(&ctx->code, blob_len) != 0) return -1;
    memcpy(ctx->code.data + ctx->code.size, blob, blob_len);
    ctx->code.size += blob_len;
    data_end = ctx->code.size;

    lea_disp = (int64_t)data_start - (int64_t)(lea_disp_off + 4);
    jmp_disp = (int64_t)data_end - (int64_t)(jmp_disp_off + 4);
    if (lea_disp < INT32_MIN || lea_disp > INT32_MAX) return -1;
    if (jmp_disp < INT32_MIN || jmp_disp > INT32_MAX) return -1;
    if (mc_patch_u32(&ctx->code, lea_disp_off, (uint32_t)(int32_t)lea_disp) != 0) return -1;
    return mc_patch_u32(&ctx->code, jmp_disp_off, (uint32_t)(int32_t)jmp_disp);
}

static int mc_emit_win64_callback_thunk_ptr(McCtx *ctx, const char *target_name) {
    size_t lea_disp_off;
    size_t jmp_disp_off;
    size_t thunk_off;
    size_t thunk_end;
    size_t call_rel_off;
    int64_t lea_disp;
    int64_t jmp_disp;

    if (!ctx || !target_name || !mc_is_x64(ctx) || ctx->target_format != FORMAT_EXE) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0) return -1; /* lea rax, [rip+thunk] */
    lea_disp_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0xE9) != 0) return -1; /* jmp after thunk */
    jmp_disp_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;

    thunk_off = ctx->code.size;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xCF) != 0) return -1; /* mov rdi, rcx */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xD6) != 0) return -1; /* mov rsi, rdx */
    if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov rdx, r8 */
    if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC9) != 0) return -1; /* mov rcx, r9 */
    if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x44) != 0 ||
        mc_emit_u8(&ctx->code, 0x24) != 0 || mc_emit_u8(&ctx->code, 0x28) != 0) return -1; /* mov r8, [rsp+0x28] */
    if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x4C) != 0 ||
        mc_emit_u8(&ctx->code, 0x24) != 0 || mc_emit_u8(&ctx->code, 0x30) != 0) return -1; /* mov r9, [rsp+0x30] */

    /* 垫齐16字节栈(Windows Caller调用Thunk本身会让rsp%16=8)，保护内部SysV target兼容性 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x08) != 0) return -1; /* sub rsp, 8 */

    if (mc_emit_u8(&ctx->code, 0xE8) != 0) return -1; /* call target */
    call_rel_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
    if (mc_ctx_add_call_fixup(ctx, target_name, call_rel_off, 4) != 0) return -1;

    /* 恢复栈 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x08) != 0) return -1; /* add rsp, 8 */

    if (mc_emit_u8(&ctx->code, 0xC3) != 0) return -1; /* ret */

    thunk_end = ctx->code.size;
    lea_disp = (int64_t)thunk_off - (int64_t)(lea_disp_off + 4);
    jmp_disp = (int64_t)thunk_end - (int64_t)(jmp_disp_off + 4);
    if (lea_disp < INT32_MIN || lea_disp > INT32_MAX) return -1;
    if (jmp_disp < INT32_MIN || jmp_disp > INT32_MAX) return -1;
    if (mc_patch_u32(&ctx->code, lea_disp_off, (uint32_t)(int32_t)lea_disp) != 0) return -1;
    return mc_patch_u32(&ctx->code, jmp_disp_off, (uint32_t)(int32_t)jmp_disp);
}

static int mc_emit_cstring_ptr(McCtx *ctx, const char *text) {
    size_t len;
    uint8_t *blob;
    int rc;
    if (!ctx || !text) return -1;
    len = strlen(text) + 1;
    blob = (uint8_t *)malloc(len);
    if (!blob) return -1;
    memcpy(blob, text, len);
    if (mc_is_x64(ctx) && ctx->target_format == FORMAT_EXE) {
        rc = mc_emit_inline_blob_and_lea_reg(ctx, blob, len, 0);
    } else {
        rc = mc_emit_embed_blob_and_lea_reg(ctx, blob, len, 0);
    }
    free(blob);
    return rc;
}

static int mc_emit_utf16le_ptr_reg(McCtx *ctx, const char *text, int dst_reg_low3) {
    size_t len;
    size_t i;
    uint8_t *blob;
    int rc;
    if (!ctx || !text) return -1;
    len = strlen(text) + 1;
    blob = (uint8_t *)malloc(len * 2);
    if (!blob) return -1;
    for (i = 0; i < len; ++i) {
        blob[i * 2] = (uint8_t)text[i];
        blob[i * 2 + 1] = 0;
    }
    if (mc_is_x64(ctx) && ctx->target_format == FORMAT_EXE) {
        rc = mc_emit_inline_blob_and_lea_reg(ctx, blob, len * 2, dst_reg_low3);
    } else {
        rc = mc_emit_embed_blob_and_lea_reg(ctx, blob, len * 2, dst_reg_low3);
    }
    free(blob);
    return rc;
}

static int mc_emit_dynamic_win_host_call(McCtx *ctx,
                                         const char *module_name,
                                         const char *host_name,
                                         ASTNode *call_expr,
                                         int implicit_current_process) {
    int i;
    int reg_args;
    int stack_args;
    int shadow_bytes;
    int total_args;
    int resolver_frame;
    int padding_bytes;
    int align_fix;
    const size_t module_ustr_off = 0x00;
    const size_t module_handle_off = 0x10;
    const size_t proc_astr_off = 0x18;
    const size_t proc_handle_off = 0x28;

    if (!ctx || !module_name || !host_name || !call_expr || !mc_is_x64(ctx)) return -1;

    total_args = call_expr->data.call.arg_count + (implicit_current_process ? 1 : 0);
    reg_args = total_args;
    if (reg_args > 4) reg_args = 4;
    stack_args = total_args - reg_args;
    if (stack_args < 0) stack_args = 0;
    padding_bytes = (total_args & 1) ? 8 : 0;
    
    resolver_frame = 0x50; /* Since we pad to even, total pushed + padded is always even, 0x50 maintains 16-byte alignment */

    if (padding_bytes > 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)padding_bytes) != 0) return -1;
    }

    for (i = call_expr->data.call.arg_count - 1; i >= 0; i--) {
        if (mc_emit_expr(ctx, call_expr->data.call.args[i]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
    }
    if (implicit_current_process) {
        if (mc_emit_u8(&ctx->code, 0x6A) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0) return -1;
    }

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)resolver_frame) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)module_ustr_off) != 0) return -1; /* lea rcx, [rsp+module_ustr_off] */
    if (mc_emit_utf16le_ptr_reg(ctx, module_name, 2) != 0) return -1; /* rdx */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
        mc_emit_u32(&ctx->code, EXE_HOST_IAT_MARK_RTLINITUNICODESTRING) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0 || mc_emit_u32(&ctx->code, 0) != 0) return -1; /* rcx = NULL */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0xC2) != 0 || mc_emit_u32(&ctx->code, 0) != 0) return -1; /* rdx = 0 */
    if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)module_ustr_off) != 0) return -1; /* lea r8, [rsp+module_ustr_off] */
    if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)module_handle_off) != 0) return -1; /* lea r9, [rsp+module_handle_off] */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
        mc_emit_u32(&ctx->code, EXE_HOST_IAT_MARK_LDRLOADDLL) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;

    if (mc_emit_cstring_ptr(ctx, host_name) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)(proc_astr_off + 8)) != 0) return -1; /* buffer */
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)proc_astr_off) != 0 ||
        mc_emit_u16(&ctx->code, (uint16_t)strlen(host_name)) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)(proc_astr_off + 2)) != 0 ||
        mc_emit_u16(&ctx->code, (uint16_t)(strlen(host_name) + 1)) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)module_handle_off) != 0) return -1; /* rcx=module */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x54) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)proc_astr_off) != 0) return -1; /* rdx=&astr */
    if (mc_emit_u8(&ctx->code, 0x45) != 0 || mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* xor r8d, r8d */
    if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)proc_handle_off) != 0) return -1; /* r9=&proc */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
        mc_emit_u32(&ctx->code, EXE_HOST_IAT_MARK_LDRGETPROCEDUREADDRESS) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)proc_handle_off) != 0) return -1; /* mov rax, [rsp+proc_handle_off] */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, (uint8_t)resolver_frame) != 0) return -1;

    for (i = 0; i < reg_args; i++) {
        if (mc_emit_pop_win_argreg(ctx, i) != 0) return -1;
    }

    /* 解析器阶段按 total_args 奇偶对齐，最终 call 还需按 stack_args 奇偶对齐：
     * 两者冲突时（1/3 个寄存器参数）补 8 字节并计入清理量。 */
    align_fix = (((padding_bytes >> 3) + stack_args) & 1) ? 8 : 0;
    if (align_fix > 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)align_fix) != 0) return -1;
    }

    shadow_bytes = 32;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)shadow_bytes) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x81) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u32(&ctx->code, (uint32_t)(shadow_bytes + stack_args * 8 + padding_bytes + align_fix)) != 0) return -1;
    return 0;
}

static int mc_emit_exe_portal_print_call(McCtx *ctx) {
    if (!ctx || !mc_is_x64(ctx)) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x60) != 0) return -1; /* sub rsp, 0x60 */

    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, EXE_PORTAL_SLOT_STDOUT_HANDLE) != 0) return -1; /* mov rcx, [r12+0x10] */
    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1; /* xor edx, edx */
    if (mc_emit_u8(&ctx->code, 0x45) != 0 || mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* xor r8d, r8d */
    if (mc_emit_u8(&ctx->code, 0x45) != 0 || mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xC9) != 0) return -1; /* xor r9d, r9d */

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* lea rax, [rsp+0x48] */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* mov [rsp+0x20], rax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x7C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 0x28) != 0) return -1; /* mov [rsp+0x28], rdi */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x74) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 0x30) != 0) return -1; /* mov [rsp+0x30], rsi */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 0x38) != 0 || mc_emit_u32(&ctx->code, 0) != 0) return -1; /* mov qword [rsp+0x38], 0 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 0x40) != 0 || mc_emit_u32(&ctx->code, 0) != 0) return -1; /* mov qword [rsp+0x40], 0 */

    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x04) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0) return -1; /* mov rax, [r12] */
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* call rax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x60) != 0) return -1; /* add rsp, 0x60 */
    return 0;
}

static int mc_emit_dynamic_sys_host_call(McCtx *ctx, const char *host_name, ASTNode *call_expr) {
    int i;
    int total_args;
    int reg_args;
    int stack_args;
    int shadow_bytes;
    int padding_bytes;
    int resolver_frame;
    int align_fix;
    
    if (!ctx || !host_name || !call_expr || (!mc_is_x64(ctx) && !mc_is_aarch64(ctx))) return -1;
    
    total_args = call_expr->data.call.arg_count;
    reg_args = total_args;
    if (mc_is_aarch64(ctx)) {
        if (reg_args > 8) reg_args = 8;
    } else {
        if (reg_args > 4) reg_args = 4;
    }
    stack_args = total_args - reg_args;
    if (stack_args < 0) stack_args = 0;
    
    if (mc_is_aarch64(ctx)) {
        /* AArch64 工业级内联内核 API 解析器 */
        padding_bytes = (stack_args & 1) ? 8 : 0;
        resolver_frame = 32; /* 16 字节 UNICODE_STRING, 16 字节栈对齐 */
        
        if (stack_args > 0 || padding_bytes > 0) {
            uint32_t total_stack = (uint32_t)(stack_args * 16 + padding_bytes);
            if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, (uint16_t)total_stack)) != 0) return -1;
        }
        
        for (i = total_args - 1; i >= 0; i--) {
            if (mc_emit_expr(ctx, call_expr->data.call.args[i]) != 0) return -1;
            if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
        }
        
        if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, resolver_frame)) != 0) return -1;
        
        /* 呼叫 RtlInitUnicodeString( &func_ustr, L"FuncName" ) */
        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(0, 31, 0)) != 0) return -1; /* X0 = SP */
        if (mc_emit_utf16le_ptr_reg(ctx, host_name, 1) != 0) return -1; /* X1 = L"FuncName" */
        
        if (mc_emit_a64_insn(&ctx->code, 0x90000009u) != 0) return -1; /* ADRP X9, 0 */
        if (mc_emit_a64_insn(&ctx->code, 0xF9400129u) != 0) return -1; /* LDR X9, [X9, 0] */
        if (mc_emit_a64_insn(&ctx->code, 0xD63F0120u) != 0) return -1; /* BLR X9 */
        if (mc_emit_a64_insn(&ctx->code, 0x14000003u) != 0) return -1; /* B +12 */
        if (mc_emit_u32(&ctx->code, WSYS_IAT_MARK_RTLINITUNICODESTRING) != 0) return -1;
        if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
        
        /* 呼叫 MmGetSystemRoutineAddress( &func_ustr ) */
        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(0, 31, 0)) != 0) return -1; /* X0 = SP */
        
        if (mc_emit_a64_insn(&ctx->code, 0x90000009u) != 0) return -1; /* ADRP X9, 0 */
        if (mc_emit_a64_insn(&ctx->code, 0xF9400129u) != 0) return -1; /* LDR X9, [X9, 0] */
        if (mc_emit_a64_insn(&ctx->code, 0xD63F0120u) != 0) return -1; /* BLR X9 */
        if (mc_emit_a64_insn(&ctx->code, 0x14000003u) != 0) return -1; /* B +12 */
        if (mc_emit_u32(&ctx->code, WSYS_IAT_MARK_MMGETSYSTEMROUTINEADDRESS) != 0) return -1;
        if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
        
        if (mc_emit_a64_move_reg(ctx, 9, 0) != 0) return -1; /* 目标函数地址转移至 X9 留作最后唤醒 */
        
        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, resolver_frame)) != 0) return -1;
        
        for (i = 0; i < reg_args; i++) {
            if (mc_emit_a64_pop_reg(ctx, i) != 0) return -1;
        }
        
        if (mc_emit_a64_insn(&ctx->code, 0xD63F0120u) != 0) return -1; /* BLR X9 (直接跳进未注册的内核函数) */
        
        if (stack_args > 0 || padding_bytes > 0) {
            uint32_t total_stack = (uint32_t)(stack_args * 16 + padding_bytes);
            if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, (uint16_t)total_stack)) != 0) return -1;
        }
        return 0;
    } else {
        /* x86_64 工业级内联内核 API 解析器 */
        padding_bytes = (total_args & 1) ? 8 : 0;
        resolver_frame = 0x30; /* 16 字节留给 UNICODE_STRING, 32 字节 Shadow Space */
        
        if (padding_bytes > 0) {
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
                mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)padding_bytes) != 0) return -1;
        }
        
        for (i = total_args - 1; i >= 0; i--) {
            if (mc_emit_expr(ctx, call_expr->data.call.args[i]) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* push rax */
        }
        
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)resolver_frame) != 0) return -1;

        /* 呼叫 RtlInitUnicodeString(RCX = &func_ustr, RDX = L"FuncName") */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
            mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
            mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* lea rcx, [rsp+0x20] */
            
        if (mc_emit_utf16le_ptr_reg(ctx, host_name, 2) != 0) return -1; /* RDX is 2 */
        
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
            mc_emit_u32(&ctx->code, WSYS_IAT_MARK_RTLINITUNICODESTRING) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;

        /* 呼叫 MmGetSystemRoutineAddress(RCX = &func_ustr) */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
            mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
            mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* lea rcx, [rsp+0x20] */
        
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
            mc_emit_u32(&ctx->code, WSYS_IAT_MARK_MMGETSYSTEMROUTINEADDRESS) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;
        
        /* 将返回的内核 API 绝对地址藏于 R10，免于后续 POP 灾难 */
        if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov r10, rax */
        
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, (uint8_t)resolver_frame) != 0) return -1;

        for (i = 0; i < reg_args; i++) {
            if (mc_emit_pop_win_argreg(ctx, i) != 0) return -1;
        }

        /* 解析器阶段按 total_args 奇偶对齐，最终 call 还需按 stack_args 奇偶对齐 */
        align_fix = (((padding_bytes >> 3) + stack_args) & 1) ? 8 : 0;
        if (align_fix > 0) {
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
                mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)align_fix) != 0) return -1;
        }

        shadow_bytes = 32;
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)shadow_bytes) != 0) return -1;
        
        if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1; /* call r10 */
        
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x81) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u32(&ctx->code, (uint32_t)(shadow_bytes + stack_args * 8 + padding_bytes + align_fix)) != 0) return -1;
        
        return 0;
    }
}

static int mc_emit_exe_portal_import_slot_init(McCtx *ctx, uint8_t slot_offset, uint32_t iat_marker) {
    if (!ctx || !mc_is_x64(ctx)) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
        mc_emit_u32(&ctx->code, iat_marker) != 0) return -1; /* mov rax, [rip+iat] */
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, slot_offset) != 0) return -1; /* mov [r12+slot], rax */
    return 0;
}

static int mc_emit_exe_host_call_a64(McCtx *ctx, uint32_t iat_marker, ASTNode *call_expr) {
    int i;
    int total_args;
    int reg_args;
    int stack_args;
    int padding_bytes;
    
    if (!ctx || !call_expr || !mc_is_aarch64(ctx)) return -1;
    
    total_args = call_expr->data.call.arg_count;
    reg_args = total_args;
    if (reg_args > 8) reg_args = 8;
    stack_args = total_args - reg_args;
    if (stack_args < 0) stack_args = 0;
    padding_bytes = (stack_args & 1) ? 8 : 0;
    
    /* 分配用于容纳多余参数及 16 字节对齐的栈空间 */
    if (stack_args > 0 || padding_bytes > 0) {
        uint32_t total_stack = (uint32_t)(stack_args * 16 + padding_bytes);
        if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, (uint16_t)total_stack)) != 0) return -1;
    }
    
    /* 逆序计算并将参数压栈 */
    for (i = total_args - 1; i >= 0; i--) {
        if (mc_emit_expr(ctx, call_expr->data.call.args[i]) != 0) return -1;
        if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
    }
    
    /* 弹出前 8 个参数装载至 AArch64 标准参数寄存器 X0 - X7 */
    for (i = 0; i < reg_args; i++) {
        if (mc_emit_a64_pop_reg(ctx, i) != 0) return -1;
    }
    
    if (mc_emit_a64_insn(&ctx->code, 0x90000009u) != 0) return -1; /* ADRP X9, 0 */
    if (mc_emit_a64_insn(&ctx->code, 0xF9400129u) != 0) return -1; /* LDR X9, [X9, 0] */
    if (mc_emit_a64_insn(&ctx->code, 0xD63F0120u) != 0) return -1; /* BLR X9 */
    if (mc_emit_a64_insn(&ctx->code, 0x14000003u) != 0) return -1; /* B +12 */
    if (mc_emit_u32(&ctx->code, iat_marker) != 0) return -1;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
    /* 清理栈帧 */
    if (stack_args > 0 || padding_bytes > 0) {
        uint32_t total_stack = (uint32_t)(stack_args * 16 + padding_bytes);
        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, (uint16_t)total_stack)) != 0) return -1;
    }
    return 0;
}

static int mc_emit_exe_host_call(McCtx *ctx, uint32_t iat_marker, ASTNode *call_expr, int implicit_current_process) {
    int i;
    int total_args;
    int reg_args;
    int stack_args;
    int shadow_bytes;
    int padding_bytes;

    if (!ctx || !call_expr || !mc_is_x64(ctx)) return -1;

    total_args = call_expr->data.call.arg_count + (implicit_current_process ? 1 : 0);
    reg_args = total_args;
    if (reg_args > 4) reg_args = 4;
    stack_args = total_args - reg_args;
    if (stack_args < 0) stack_args = 0;
    padding_bytes = (stack_args & 1) ? 8 : 0;

    if (padding_bytes > 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)padding_bytes) != 0) return -1;
    }

    for (i = call_expr->data.call.arg_count - 1; i >= 0; i--) {
        if (mc_emit_expr(ctx, call_expr->data.call.args[i]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* push rax */
    }

    if (implicit_current_process) {
        if (mc_emit_u8(&ctx->code, 0x6A) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0) return -1; /* push -1 */
    }

    for (i = 0; i < reg_args; i++) {
        if (mc_emit_pop_win_argreg(ctx, i) != 0) return -1;
    }

    shadow_bytes = 32;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)shadow_bytes) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
        mc_emit_u32(&ctx->code, iat_marker) != 0) return -1; /* mov rax, [rip+iat] */
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x81) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u32(&ctx->code, (uint32_t)(shadow_bytes + stack_args * 8 + padding_bytes)) != 0) return -1;
    return 0;
}

static int mc_emit_raw_print_call(McCtx *ctx) {
    if (!ctx) return -1;
    
    if (ctx->machine_bits == 16) {
        /* mov dx, 0x3F8 */
        if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
        if (mc_emit_u16(&ctx->code, 0x03F8) != 0) return -1;
        /* test si, si */
        if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xF6) != 0) return -1;
        /* jz done (+7) */
        if (mc_emit_u8(&ctx->code, 0x74) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0) return -1;
        /* loop: mov al, [di] */
        if (mc_emit_u8(&ctx->code, 0x8A) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
        /* out dx, al */
        if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1;
        /* inc di */
        if (mc_emit_u8(&ctx->code, 0x47) != 0) return -1;
        /* dec si */
        if (mc_emit_u8(&ctx->code, 0x4E) != 0) return -1;
        /* jnz loop (-7 = 0xF9) */
        if (mc_emit_u8(&ctx->code, 0x75) != 0 || mc_emit_u8(&ctx->code, 0xF9) != 0) return -1;
        return 0;
    } else {
        /* 32/64 bit */
        if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
        if (mc_emit_u32(&ctx->code, 0x000003F8) != 0) return -1;
        
        if (ctx->machine_bits == 64 && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xF6) != 0) return -1;
        
        if (mc_emit_u8(&ctx->code, 0x74) != 0 || mc_emit_u8(&ctx->code, 0x0B) != 0) return -1;
        
        if (mc_emit_u8(&ctx->code, 0x8A) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1;
        
        if (ctx->machine_bits == 64 && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;
        
        if (ctx->machine_bits == 64 && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xCE) != 0) return -1;
        
        if (mc_emit_u8(&ctx->code, 0x75) != 0 || mc_emit_u8(&ctx->code, 0xF5) != 0) return -1;
        return 0;
    }
}

static int mc_emit_raw_print_bytes_immediate(McCtx *ctx, const uint8_t *buf, size_t len) {
    size_t i;
    if (!ctx || !buf) return -1;

    if (mc_is_aarch64(ctx)) {
        /*
         * AArch64 bare-metal surface contract:
         * - print(): copy text cells into the shared text surface at 0x000B8000
         * - comp(): push bytes into the serial data register at 0x09000000
         *
         * Device initialization remains the responsibility of AE source code.
         * The compiler only emits the transport layer, matching the x86 ROM policy.
         */
        if (mc_emit_a64_load_imm_reg(ctx, 9, 0x000B8000u) != 0) return -1; /* x9  = text surface */
        if (mc_emit_a64_load_imm_reg(ctx, 10, 0x09000000u) != 0) return -1; /* x10 = UART DR */

        for (i = 0; i < len; i++) {
            uint8_t ch = buf[i];

            if (mc_emit_a64_load_imm_reg(ctx, 11, (uint64_t)ch) != 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(11, 10, 0)) != 0) return -1;

            if (ch == '\n') {
                if (mc_emit_a64_adjust_reg_imm(ctx, 9, 9, 160) != 0) return -1;
                continue;
            }

            if (mc_emit_a64_load_imm_reg(ctx, 11, (uint64_t)(0x0F00u | (uint16_t)ch)) != 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_strh_imm(11, 9, 0)) != 0) return -1;
            if (mc_emit_a64_adjust_reg_imm(ctx, 9, 9, 2) != 0) return -1;
        }
        return 0;
    }
    
    /*
     * [修复] 移除所有硬编码的硬件初始化逻辑 (UART Init / VGA Init)。
     * 遵循硬件层直通理念，假定开发者已在外围配置好硬件时钟和属性。
     * 此处仅进行最纯粹的物理端口 (0x3F8/0xE9) 和显存地址 (0xB8000) 的数据推送。
     */
    if (ctx->machine_bits == 16) {
        if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1; /* mov ax, 0xB800 */
        if (mc_emit_u16(&ctx->code, 0xB800u) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov es, ax */
        if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0) return -1; /* xor di, di */
        
        for (i = 0; i < len; i++) {
            uint8_t ch = buf[i];
            
            /* COM1 (0x3F8) 和 debugcon (0xE9) 推流 */
            if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1; /* mov dx, 0x3F8 */
            if (mc_emit_u16(&ctx->code, 0x03F8u) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xB0) != 0) return -1; /* mov al, imm8 */
            if (mc_emit_u8(&ctx->code, ch) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1; /* out dx, al */
            
            if (mc_emit_u8(&ctx->code, 0xE6) != 0) return -1; /* out imm8, al */
            if (mc_emit_u8(&ctx->code, 0xE9) != 0) return -1; /* port 0xE9 */
            
            /* VGA 文本缓冲写入 */
            if (ch == '\n') {
                if (mc_emit_u8(&ctx->code, 0x81) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0) return -1; /* add di, 160 */
                if (mc_emit_u16(&ctx->code, 160u) != 0) return -1;
                continue;
            }
            if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1; /* mov ax, imm16 */
            if (mc_emit_u16(&ctx->code, (uint16_t)(0x0F00u | (uint16_t)ch)) != 0) return -1; /* 亮白底黑字属性 */
            if (mc_emit_u8(&ctx->code, 0x26) != 0) return -1; /* es: */
            if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0) return -1; /* mov [di], ax */
            if (mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 || mc_emit_u8(&ctx->code, 0x02) != 0) return -1; /* add di, 2 */
        }
        return 0;
    }

    if (ctx->machine_bits == 32 || ctx->machine_bits == 64) {
        if (mc_emit_u8(&ctx->code, 0xBF) != 0) return -1; /* mov edi, 0x000B8000 */
        if (mc_emit_u32(&ctx->code, 0x000B8000u) != 0) return -1;
        
        for (i = 0; i < len; i++) {
            uint8_t ch = buf[i];
            
            /* COM1 输出 */
            if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1; /* mov edx, 0x3F8 */
            if (mc_emit_u32(&ctx->code, 0x000003F8u) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xB0) != 0) return -1; /* mov al, imm8 */
            if (mc_emit_u8(&ctx->code, ch) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1; /* out dx, al */
            
            /* Debugcon */
            if (mc_emit_u8(&ctx->code, 0xE6) != 0) return -1; /* out imm8, al */
            if (mc_emit_u8(&ctx->code, 0xE9) != 0) return -1;
            
            /* VGA 缓冲 */
            if (ch == '\n') {
                if (mc_emit_u8(&ctx->code, 0x81) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0) return -1; /* add edi, 160 */
                if (mc_emit_u32(&ctx->code, 160u) != 0) return -1;
                continue;
            }
            if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0) return -1; /* mov ax, imm16 */
            if (mc_emit_u16(&ctx->code, (uint16_t)(0x0F00u | (uint16_t)ch)) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0) return -1; /* mov [edi/rdi], ax */
            if (ctx->machine_bits == 64) {
                if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
            }
            if (mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 || mc_emit_u8(&ctx->code, 0x02) != 0) return -1; /* add edi/rdi, 2 */
        }
        return 0;
    }
    
    return -1;
}

static int mc_emit_uefi_print_call(McCtx *ctx) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) return -1;
    if (ctx->uefi_system_table_offset < 0) {
        if (mc_emit_load_rsi_from_stack(ctx, ctx->uefi_system_table_offset) != 0) return -1;
    } else {
        if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xFE) != 0) return -1; /* mov rsi, r15 */
    }
    
    /* 修正 UEFI Print 过程，确保对齐与调用约定安全 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x46) != 0 || mc_emit_u8(&ctx->code, 0x40) != 0) return -1; /* mov rax, [rsi+0x40] -> ConOut */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; /* mov rcx, rax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x40) != 0 || mc_emit_u8(&ctx->code, 0x08) != 0) return -1; /* mov rax, [rax+0x08] -> OutputString */
    
    /* Microsoft x64 ABI shadow space: keep the call-site 16-byte aligned and
     * reserve the required 32 bytes for the callee. */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* sub rsp, 0x20 */
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* call rax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* add rsp, 0x20 */
    return 0;
}

static int mc_emit_comp_bytes_immediate(McCtx *ctx, const uint8_t *buf, size_t len) {
    size_t i;
    if (!ctx || !buf) return -1;

    if (mc_is_aarch64(ctx)) {
        if (mc_emit_a64_load_imm_reg(ctx, 10, 0x09000000u) != 0) return -1;
        for (i = 0; i < len; i++) {
            if (mc_emit_a64_load_imm_reg(ctx, 11, (uint64_t)buf[i]) != 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(11, 10, 0)) != 0) return -1;
        }
        return 0;
    }

    /*
     * [修复] 移除干扰性的状态查询轮询 (test al, 0x20)。
     * 在早期的 QEMU 或冷启动硬件状态下，读取状态寄存器未准备好可能导致流挂起。
     * 直接强制向数据端口推流，保障最低限度的 ROM 调试链路活跃。
     */
    for (i = 0; i < len; i++) {
        uint8_t ch = buf[i];
        if (ctx->machine_bits == 16) {
            /* mov dx, 0x3F8; mov al, ch; out dx, al */
            if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
            if (mc_emit_u16(&ctx->code, 0x03F8u) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xB0) != 0 || mc_emit_u8(&ctx->code, ch) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1;
            continue;
        }
        if (ctx->machine_bits == 32 || ctx->machine_bits == 64) {
            /* mov edx, 0x3F8; mov al, ch; out dx, al */
            if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
            if (mc_emit_u32(&ctx->code, 0x03F8u) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xB0) != 0 || mc_emit_u8(&ctx->code, ch) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

static int mc_emit_vga_font_write8x16(McCtx *ctx, uint8_t code,
                                      uint8_t r0, uint8_t r1, uint8_t r2, uint8_t r3,
                                      uint8_t r4, uint8_t r5, uint8_t r6, uint8_t r7) {
    uint16_t di;
    uint8_t rows[8];
    int i;
    if (!ctx) return -1;
    if (ctx->target_format != 8) return -1; /* FORMAT_ROM only */
    if (ctx->machine_bits != 16) return -1; /* real-mode font plane write */

    rows[0] = r0; rows[1] = r1; rows[2] = r2; rows[3] = r3;
    rows[4] = r4; rows[5] = r5; rows[6] = r6; rows[7] = r7;

    /* VGA font memory is exposed via plane 2 at A000:0000, with 32 bytes per glyph slot. */
    di = (uint16_t)((uint16_t)code << 5); /* code * 32 */

    /* mov ax,0xA000; mov es,ax; mov di,imm16 */
    if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1;
    if (mc_emit_u16(&ctx->code, 0xA000u) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov es,ax */
    if (mc_emit_u8(&ctx->code, 0xBF) != 0) return -1; /* mov di, imm16 */
    if (mc_emit_u16(&ctx->code, di) != 0) return -1;

    for (i = 0; i < 8; i++) {
        uint8_t b = rows[i];
        /* mov al, imm8 */
        if (mc_emit_u8(&ctx->code, 0xB0) != 0) return -1;
        if (mc_emit_u8(&ctx->code, b) != 0) return -1;
        /* mov es:[di], al ; inc di ; mov es:[di], al ; inc di */
        if (mc_emit_u8(&ctx->code, 0x26) != 0) return -1; /* ES: */
        if (mc_emit_u8(&ctx->code, 0x88) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0) return -1; /* mov [di], al */
        if (mc_emit_u8(&ctx->code, 0x47) != 0) return -1; /* inc di */
        if (mc_emit_u8(&ctx->code, 0x26) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x88) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x47) != 0) return -1;
    }
    return 0;
}

static int mc_emit_a64_adrp_add(McBuf *b, int rd, int rn, uint32_t add_imm) {
    if (!b || rd < 0 || rd > 31 || rn < 0 || rn > 31) return -1;
    if (mc_emit_u32(b, 0x90000000u | (uint32_t)rd) != 0) return -1;
    return mc_emit_u32(b, 0x91000000u | ((add_imm & 0xFFFu) << 10) |
                          ((uint32_t)rn << 5) | (uint32_t)rd);
}

/* Patch one ADRP (page delta in bytes) and one ADD-immediate at off/off+4.
 * The immediate is patched by the caller with the low 12 bits of the target. */
static int mc_patch_a64_adrp_add(McBuf *b, size_t off, int64_t page_disp,
                                 uint32_t add_imm) {
    uint32_t insn;
    uint32_t rd;
    if (!b || off + 8 > b->size) return -1;
    if (page_disp < -(1LL << 32) || page_disp >= (1LL << 32)) return -1;
    insn = mc_read_u32(b, off);
    rd = insn & 31u;
    {
        uint32_t immlo = (uint32_t)(page_disp >> 12) & 3u;
        uint32_t immhi = (uint32_t)(page_disp >> 14) & 0x7FFFFu;
        uint32_t adrp = 0x90000000u | (immlo << 29) | (immhi << 5) | rd;
        if (mc_patch_u32(b, off, adrp) != 0) return -1;
    }
    {
        uint32_t insn2 = mc_read_u32(b, off + 4);
        uint32_t rn = (insn2 >> 5) & 31u;
        uint32_t add = 0x91000000u | ((add_imm & 0xFFFu) << 10) |
                       (rn << 5) | (insn2 & 31u);
        if (mc_patch_u32(b, off + 4, add) != 0) return -1;
    }
    return 0;
}

static int mc_emit_embed_blob_and_lea_reg(McCtx *ctx, const uint8_t *blob, size_t blob_len, int dst_reg_low3) {
    size_t truth_pos;
    uint8_t modrm;
    if (!ctx || !blob || blob_len == 0 || dst_reg_low3 < 0 || dst_reg_low3 > 7) return -1;
    if (blob_len > 0x7FFFFFFFul) return -1;
    
    /* 1. 将数据剥离到 ConstantTruth 缓冲区，保持 ActFlow 纯净 */
    truth_pos = ctx->truth.size;
    if (mc_reserve(&ctx->truth, blob_len) != 0) return -1;
    memcpy(ctx->truth.data + ctx->truth.size, blob, blob_len);
    ctx->truth.size += blob_len;
    
    /* 2. 发射取址指令到 ActFlow */
    if (mc_is_aarch64(ctx)) {
        /* Far-capable ADRP+ADD against the eventual ConstantTruth address. */
        if (mc_emit_a64_adrp_add(&ctx->code, dst_reg_low3, dst_reg_low3, 0) != 0) return -1;
    } else {
        modrm = (uint8_t)(0x05 | ((dst_reg_low3 & 0x7) << 3));
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 || mc_emit_u8(&ctx->code, modrm) != 0) return -1;
    }
    
    /* 3. 记录真理修复点 (disp32 的位置) */
    if (ctx->truth_fixup_count >= ctx->truth_fixup_cap) {
        ctx->truth_fixup_cap = ctx->truth_fixup_cap == 0 ? 32 : ctx->truth_fixup_cap * 2;
        McTruthFixup *grown = (McTruthFixup *)realloc(ctx->truth_fixups, ctx->truth_fixup_cap * sizeof(McTruthFixup));
        if (!grown) return -1;
        ctx->truth_fixups = grown;
    }
    ctx->truth_fixups[ctx->truth_fixup_count].code_off = mc_is_aarch64(ctx) ? (ctx->code.size - 8) : ctx->code.size;
    ctx->truth_fixups[ctx->truth_fixup_count].truth_off = truth_pos;
    ctx->truth_fixups[ctx->truth_fixup_count].form = mc_is_aarch64(ctx) ? 1u : 0u;
    ctx->truth_fixup_count++;
    
    /* 4. 发射占位符等待最终化时覆写 */
    if (mc_is_aarch64(ctx)) {
        return 0;
    }
    return mc_emit_u32(&ctx->code, 0);
}

/* core/toolsC/compiler/src/middleend/codegen/aec_codegen.c */
static int mc_record_truth_addr_fixup(McCtx *ctx, size_t truth_off, int dst_reg_low3) {
    uint8_t modrm;
    if (!ctx || dst_reg_low3 < 0 || dst_reg_low3 > 7) return -1;
    if (mc_is_aarch64(ctx)) {
        /* Far-capable ADRP+ADD against the eventual ConstantTruth address. */
        if (mc_emit_a64_adrp_add(&ctx->code, dst_reg_low3, dst_reg_low3, 0) != 0) return -1;
    } else {
        modrm = (uint8_t)(0x05 | ((dst_reg_low3 & 0x7) << 3));
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 || mc_emit_u8(&ctx->code, modrm) != 0) return -1;
    }
    if (ctx->truth_fixup_count >= ctx->truth_fixup_cap) {
        ctx->truth_fixup_cap = ctx->truth_fixup_cap == 0 ? 32 : ctx->truth_fixup_cap * 2;
        McTruthFixup *grown = (McTruthFixup *)realloc(ctx->truth_fixups, ctx->truth_fixup_cap * sizeof(McTruthFixup));
        if (!grown) return -1;
        ctx->truth_fixups = grown;
    }
    ctx->truth_fixups[ctx->truth_fixup_count].code_off = mc_is_aarch64(ctx) ? (ctx->code.size - 8) : ctx->code.size;
    ctx->truth_fixups[ctx->truth_fixup_count].truth_off = truth_off;
    ctx->truth_fixups[ctx->truth_fixup_count].form = mc_is_aarch64(ctx) ? 1u : 0u;
    ctx->truth_fixup_count++;
    if (mc_is_aarch64(ctx)) return 0;
    return mc_emit_u32(&ctx->code, 0);
}

static int mc_record_pulse_mem_addr_fixup(McCtx *ctx, size_t pulse_off, int dst_reg_low3) {
    uint8_t modrm;
    if (!ctx || dst_reg_low3 < 0 || dst_reg_low3 > 7) return -1;
    if (mc_is_aarch64(ctx)) {
        /* Far-capable ADRP+ADD against the eventual ConstantTruth address. */
        if (mc_emit_a64_adrp_add(&ctx->code, dst_reg_low3, dst_reg_low3, 0) != 0) return -1;
    } else {
        modrm = (uint8_t)(0x05 | ((dst_reg_low3 & 0x7) << 3));
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 || mc_emit_u8(&ctx->code, modrm) != 0) return -1;
    }
    if (ctx->truth_fixup_count >= ctx->truth_fixup_cap) {
        ctx->truth_fixup_cap = ctx->truth_fixup_cap == 0 ? 32 : ctx->truth_fixup_cap * 2;
        McTruthFixup *grown = (McTruthFixup *)realloc(ctx->truth_fixups, ctx->truth_fixup_cap * sizeof(McTruthFixup));
        if (!grown) return -1;
        ctx->truth_fixups = grown;
    }
    ctx->truth_fixups[ctx->truth_fixup_count].code_off = mc_is_aarch64(ctx) ? (ctx->code.size - 8) : ctx->code.size;
    ctx->truth_fixups[ctx->truth_fixup_count].form = mc_is_aarch64(ctx) ? 1u : 0u;
    /* 用最高位 1ULL << 63 标记这是对 PulseMemory 的相对引用 */
    ctx->truth_fixups[ctx->truth_fixup_count].truth_off = pulse_off | (1ULL << 63);
    ctx->truth_fixup_count++;
    if (mc_is_aarch64(ctx)) return 0;
    return mc_emit_u32(&ctx->code, 0);
}

/* Measure the NUL-terminated string whose head is in X0; the length lands in
 * X9.  Clobbers X9/X10 only.  The runtime integer-print helpers (dec/hex)
 * format into a stack buffer and hand its head to print via X0 -- i.e. they
 * call mc_emit_print_buffer with buf == NULL -- so the ABI-SYSCALL and Darwin
 * paths measure the string at runtime instead of rejecting it. */
static int mc_emit_a64_runtime_strlen_x9(McCtx *ctx) {
    size_t loop_start;
    int64_t disp_words;
    int32_t offset;
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, 0) != 0) return -1;                        /* X9  = 0     */
    loop_start = ctx->code.size;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldrb_reg(10, 0, 9)) != 0) return -1;  /* LDRB W10, [X0, X9] */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(10)) != 0) return -1;        /* CMP  W10, #0 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_b_cond(0, 2)) != 0) return -1;        /* B.EQ +2 (done) */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(9, 9, 1)) != 0) return -1;    /* ADD  X9, X9, #1 */
    disp_words = (int64_t)loop_start - (int64_t)ctx->code.size;
    offset = (int32_t)(disp_words / 4);
    return mc_emit_a64_insn(&ctx->code, a64_insn_b_cond(1, offset));                /* B.NE loop */
}

/* write(fd, X0-string, len) on the raw-syscall ABI: X9 holds the length
 * (mc_emit_a64_runtime_strlen_x9), then the standard svc sequence. */
static int mc_emit_a64_runtime_write_x0_string(McCtx *ctx, int64_t fd,
                                               const char *number_reg,
                                               uint64_t number) {
    int nreg;
    if (mc_emit_a64_runtime_strlen_x9(ctx) != 0) return -1;
    if (mc_emit_a64_move_reg(ctx, 1, 0) != 0) return -1;      /* X1 = buf */
    if (mc_emit_a64_move_reg(ctx, 2, 9) != 0) return -1;      /* X2 = n   */
    if (mc_emit_mov_acc_imm(ctx, fd) != 0) return -1;         /* X0 = fd  */
    nreg = mc_a64_reg_id_from_name(number_reg);
    if (nreg < 0) nreg = 8; /* Linux AArch64 default */
    if (mc_emit_a64_load_imm_reg(ctx, nreg, number) != 0) return -1;
    return mc_emit_a64_insn(&ctx->code, A64_INSN_SVC_0);
}

static int mc_emit_print_buffer(McCtx *ctx, McPrintMode mode, const uint8_t *buf, size_t len) {
    if (!ctx) return -1;
    /* buf == NULL means "the string is already in X0" (runtime integer
     * formatting); only the two aarch64 hosted-ABI modes accept that shape. */
    if (!buf && mode != MC_PRINT_MODE_ABI_SYSCALL && mode != MC_PRINT_MODE_DARWIN) return -1;
    if (mc_is_aarch64(ctx)) {
        if (mode == MC_PRINT_MODE_RAW) {
            return mc_emit_raw_print_bytes_immediate(ctx, buf, len);
        }
        
        if (mode == MC_PRINT_MODE_WSYS_DBGPRINT) {
            /* 1. 将字符串嵌入 ConstantTruth 并将地址加载到 X0 (参数1) */
            if (mc_emit_embed_blob_and_lea_reg(ctx, buf, len, 0) != 0) return -1;
            /* 2. 预留 16 字节栈帧 (ARM64 AAPCS 必须 16 字节对齐) */
            if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, 16)) != 0) return -1;
            /* 3. 调用 DbgPrint */
            if (mc_emit_a64_insn(&ctx->code, 0x90000009u) != 0) return -1; /* ADRP X9, 0 */
            if (mc_emit_a64_insn(&ctx->code, 0xF9400129u) != 0) return -1; /* LDR X9, [X9, 0] */
            if (mc_emit_a64_insn(&ctx->code, 0xD63F0120u) != 0) return -1; /* BLR X9 */
            if (mc_emit_a64_insn(&ctx->code, 0x14000003u) != 0) return -1; /* B +12 */
            if (mc_emit_u32(&ctx->code, WSYS_IAT_MARK_DBGPRINT) != 0) return -1;
            if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
            /* 4. 清理栈帧 */
            if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, 16)) != 0) return -1;
            return 0;
        }
        if (mode == MC_PRINT_MODE_ABI_SYSCALL && ctx->runtime && ctx->runtime->abi) {
            const AetheliumAbiProfile *abi = ctx->runtime->abi;
            if (abi->syscall_insn != AETHEL_ABI_SYSCALL_INSN_SVC || !abi->write.number) {
                mc_error(ctx, NULL, "ABI syscall write is not an SVC profile");
                return -1;
            }
            if (!buf) {
                /* Runtime-formatted string: the dec/hex integer helpers left the
                 * NUL-terminated buffer head in X0.  Measure it at runtime and
                 * issue write(fd, buf, n) -- no compile-time length known. */
                return mc_emit_a64_runtime_write_x0_string(ctx, abi->write.fd,
                                                           abi->syscall_number_reg,
                                                           abi->write.number);
            }
            if (len == 0) return 0;
            if (mc_emit_embed_blob_and_lea_reg(ctx, buf, len, 1) != 0) return -1; /* x1 */
            if (len > 0xFFFFFFFFu) return -1;
            if (mc_emit_mov_esi_imm32(ctx, (uint32_t)len) != 0) return -1; /* x2 */
            if (mc_emit_mov_acc_imm(ctx, (int64_t)abi->write.fd) != 0) return -1; /* x0 */
            {
                int nreg = mc_a64_reg_id_from_name(abi->syscall_number_reg);
                if (nreg < 0) nreg = 8; /* Linux AArch64 default */
                if (mc_emit_a64_load_imm_reg(ctx, nreg, abi->write.number) != 0) return -1;
            }
            return mc_emit_a64_insn(&ctx->code, A64_INSN_SVC_0);
        }
        if (mode == MC_PRINT_MODE_DARWIN) {
            const char *ws = mc_runtime_write_symbol(ctx);
            const char *wd = mc_runtime_write_dylib(ctx);
            if (!ws || !wd) {
                mc_error(ctx, NULL, "no ABI write service in the active [ABI] profile");
                return -1;
            }
            /* Darwin `write(int fd, const void *buf, size_t n)`: x0=fd, x1=buf,
             * x2=n.  The integer-formatting helpers pass their buffer in x0
             * with buf==NULL; that path is not wired to Darwin yet. */
            if (!buf) {
                /* Runtime-formatted string in X0 (see the ABI-syscall branch):
                 * measure at runtime, then write(X0=fd, X1=buf, X2=n) via the
                 * profile's dylib service. */
                if (mc_emit_a64_runtime_strlen_x9(ctx) != 0) return -1;
                if (mc_emit_a64_move_reg(ctx, 1, 0) != 0) return -1; /* X1 = buf */
                if (mc_emit_a64_move_reg(ctx, 2, 9) != 0) return -1; /* X2 = n   */
                if (mc_emit_mov_acc_imm(ctx, (int64_t)ctx->runtime->abi->write.fd) != 0) return -1;
                return mc_emit_external_call(ctx, ws, wd);
            }
            if (len == 0) return 0; /* an empty literal is a no-op; the newline is separate */
            if (mc_emit_embed_blob_and_lea_reg(ctx, buf, len, 1) != 0) return -1; /* x1 */
            if (len > 0xFFFFFFFFu) return -1;
            if (mc_emit_mov_esi_imm32(ctx, (uint32_t)len) != 0) return -1; /* x2 */
            if (mc_emit_mov_acc_imm(ctx, (int64_t)ctx->runtime->abi->write.fd) != 0) return -1; /* x0 */
            return mc_emit_external_call(ctx, ws, wd);
        }
        if (mode != MC_PRINT_MODE_SYSCALL) return -1;
        if (mc_emit_embed_blob_and_lea_reg(ctx, buf, len, 1) != 0) return -1; /* x1 */
        if (len > 0xFFFFFFFFu) return -1;
        if (mc_emit_mov_esi_imm32(ctx, (uint32_t)len) != 0) return -1; /* x2 */
        return mc_emit_syscall_print_call(ctx);
    }
    if (mode == MC_PRINT_MODE_UEFI) {
        if (mc_emit_embed_blob_and_lea_reg(ctx, buf, len, 2) != 0) return -1; /* rdx */
        return mc_emit_uefi_print_call(ctx);
    }
    if (mode == MC_PRINT_MODE_EXE_PORTAL) {
        if (mc_emit_inline_blob_and_lea_reg(ctx, buf, len, 7) != 0) return -1; /* rdi */
        if (len > 0xFFFFFFFFu) return -1;
        if (mc_emit_mov_esi_imm32(ctx, (uint32_t)len) != 0) return -1;
        return mc_emit_exe_portal_print_call(ctx);
    }
    if (mode == MC_PRINT_MODE_WSYS_DBGPRINT) {
        if (mc_emit_inline_blob_and_lea_reg(ctx, buf, len, 1) != 0) return -1; /* rcx (low3 1) */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* sub rsp, 0x20 */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
            mc_emit_u8(&ctx->code, 0x05) != 0 || mc_emit_u32(&ctx->code, WSYS_IAT_MARK_DBGPRINT) != 0) return -1; /* mov rax, [rip+iat] */
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* call rax */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* add rsp, 0x20 */
        return 0;
    }
    if (mode == MC_PRINT_MODE_RAW) {
        return mc_emit_raw_print_bytes_immediate(ctx, buf, len);
    }
    if (mc_emit_embed_blob_and_lea_reg(ctx, buf, len, 7) != 0) return -1; /* rdi */
    if (len > 0xFFFFFFFFu) return -1;
    if (mc_emit_mov_esi_imm32(ctx, (uint32_t)len) != 0) return -1;
    return (mode == MC_PRINT_MODE_RAW) ? mc_emit_raw_print_call(ctx) : mc_emit_syscall_print_call(ctx);
}

static int mc_emit_print_text(McCtx *ctx, McPrintMode mode, const char *text) {
    uint8_t *encoded = NULL;
    char *normalized = NULL;
    size_t encoded_size = 0;
    size_t i;
    size_t lf_count = 0;
    size_t out_pos = 0;
    int rc = -1;
    if (!ctx || !text) return -1;
    if (mode == MC_PRINT_MODE_UEFI) {
        for (i = 0; text[i] != '\0'; i++) {
            if (text[i] == '\n' && (i == 0 || text[i - 1] != '\r')) {
                lf_count++;
            }
        }
        if (lf_count > 0) {
            size_t in_len = strlen(text);
            normalized = (char *)malloc(in_len + lf_count + 1);
            if (!normalized) return -1;
            for (i = 0; text[i] != '\0'; i++) {
                if (text[i] == '\n' && (i == 0 || text[i - 1] != '\r')) {
                    normalized[out_pos++] = '\r';
                }
                normalized[out_pos++] = text[i];
            }
            normalized[out_pos] = '\0';
        }
        if (prepare_string_constant(normalized ? normalized : text, 4, &encoded, &encoded_size) != 0) {
            free(normalized);
            return -1;
        }
        free(normalized);
        rc = mc_emit_print_buffer(ctx, mode, encoded, encoded_size);
        free(encoded);
        return rc;
    }
    rc = mc_emit_print_buffer(ctx, mode, (const uint8_t *)text, strlen(text));
    return rc;
}

static int mc_type_name_is_integer_like(const char *type_name) {
    const char *t = mc_trim_type_prefixes(type_name);
    if (!t) return 0;
    return strcmp(t, "UInt8") == 0 ||
           strcmp(t, "Int8") == 0 ||
           strcmp(t, "UInt16") == 0 ||
           strcmp(t, "Int16") == 0 ||
           strcmp(t, "UInt32") == 0 ||
           strcmp(t, "Int32") == 0 ||
           strcmp(t, "UInt64") == 0 ||
           strcmp(t, "Int64") == 0 ||
           strcmp(t, "Bool") == 0 ||
           strcmp(t, "bool") == 0 ||
           strcmp(t, "PhysAddr") == 0 ||
           strcmp(t, "VirtAddr") == 0;
}

static const char *mc_access_runtime_type_name(McCtx *ctx, ASTNode *access) {
    ASTNode *obj;
    McSymbol *sym = NULL;
    McStructInfo *st;
    McStructField *field;
    const char *type_name = NULL;
    const char *struct_name;

    if (!ctx || !access || access->type != AST_ACCESS || !access->data.access.member) return NULL;
    obj = access->data.access.object;
    if (!obj) return NULL;

    if (obj->type == AST_IDENT && obj->data.ident.name) {
        sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj->data.ident.name);
        if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, obj->data.ident.name);
        if (sym && sym->type_name) type_name = sym->type_name;
    } else {
        type_name = mc_expr_runtime_type_name(ctx, obj);
    }
    
    if (!type_name) return NULL;

    if (strcmp(access->data.access.member, "[index]") == 0) {
        const char *t = mc_trim_type_prefixes(type_name);
        if (strncmp(t, "ptr<", 4) == 0 || strncmp(t, "view<", 5) == 0) {
            const char *start = strchr(t, '<');
            const char *end = strrchr(t, '>');
            if (start && end && end > start + 1) {
                static char elem_type[128];
                size_t len = end - start - 1;
                if (len < sizeof(elem_type)) {
                    memcpy(elem_type, start + 1, len);
                    elem_type[len] = '\0';
                    return elem_type;
                }
            }
        } else if (t[0] == '[') {
            const char *rbracket = strchr(t, ']');
            if (rbracket && rbracket[1]) {
                return rbracket + 1;
            }
        } else if (t[0] == '*') {
            return t + 1;
        }
        return NULL;
    }

    type_name = mc_trim_type_prefixes(type_name);
    struct_name = mc_extract_struct_name_from_type(type_name, "ptr<");
    if (!struct_name) struct_name = mc_extract_struct_name_from_type(type_name, "view<");
    if (!struct_name && mc_find_struct(ctx, type_name)) struct_name = type_name;
    if (!struct_name) return NULL;

    st = mc_find_struct(ctx, struct_name);
    if (!st) return NULL;
    field = mc_find_struct_field(st, access->data.access.member);
    if (!field) return NULL;
    return field->type_name;
}

static const char *mc_expr_runtime_type_name(McCtx *ctx, ASTNode *expr) {
    static const char *k_uint64 = "UInt64";
    static const char *k_int64 = "Int64";
    if (!ctx || !expr) return k_uint64;
    switch (expr->type) {
        case AST_LITERAL:
            if (expr->data.literal.is_string) return "ptr<UInt8>";
            if (expr->data.literal.is_float) return "Float64";
            return k_int64;
        case AST_IDENT: {
            McSymbol *sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, expr->data.ident.name);
            if (!sym) sym = mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, expr->data.ident.name);
            if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, expr->data.ident.name);
            return (sym && sym->type_name) ? sym->type_name : k_uint64;
        }
        case AST_ACCESS: {
            const char *t = mc_access_runtime_type_name(ctx, expr);
            return t ? t : k_uint64;
        }
        case AST_TYPECAST:
            if (expr->data.typecast.target_type && expr->data.typecast.target_type->type == AST_TYPE) {
                return expr->data.typecast.target_type->data.type.name;
            }
            return k_uint64;
        case AST_CALL: {
            /* `cast<T>(x)` / `ptr<T>(x)` / `view<T>(x)` carry their type in the
             * callee spelling; an ordinary call carries the callee's declared
             * return type.  mc_static_type_name knows both. */
            const char *st = mc_static_type_name(ctx, expr);
            return st ? st : k_uint64;
        }
        case AST_BINARY_OP:
        case AST_UNARY_OP: {
            /* A binary/unary expression's type is the class of its result: a
             * comparison is Bool, a float operation is Float/Float64.  Returning
             * k_uint64 here made `var s = a + b` (two Doubles) an untyped
             * integer slot. */
            McScalarClass c = mc_expr_scalar_class(ctx, expr);
            if (c == MC_SC_F64) return "Float64";
            if (c == MC_SC_F32) return "Float";
            if (c == MC_SC_SINT) return k_int64;
            if (c == MC_SC_BOOL) return "Bool";
            return k_uint64;
        }
        default:
            return k_uint64;
    }
}

/* ============================================================================
 * Type-directed scalar semantics (signedness + floating point).
 *
 * WHY THIS EXISTS.  The code generator used to treat every scalar as UInt64:
 *
 *   * `÷` and `%` always emitted the unsigned `div` / `udiv`;
 *   * `<`, `<=`, `>`, `>=` always emitted the unsigned condition codes;
 *   * `>>` on AArch64 always emitted `lsrv`;
 *   * a Float64 literal was truncated to `(int64_t)value` and every arithmetic
 *     operator was the integer one.
 *
 * All four are silent wrong answers, not diagnostics.  The classification below
 * is the single source of truth for "what does this expression denote", and both
 * back-ends consult it.  Composite expressions follow the usual arithmetic
 * conversions used by C-like languages:
 *
 *   * any floating operand makes the operation floating (the wider float wins);
 *   * otherwise, if any operand is unsigned the operation is unsigned;
 *   * otherwise, if any operand is signed the operation is signed;
 *   * an operand whose type cannot be named contributes no vote (unknown is
 *     treated as unsigned, which preserves the historical behaviour for the
 *     pointer/address arithmetic the language is dominated by).
 *
 * `Bool` is an unsigned 8-bit class: `!x`, comparisons and `&&`/`||` yield it.
 * ========================================================================== */

static int mc_type_name_is_float32(const char *type_name) {
    char buf[128];
    const char *t = mc_unwrap_type_text(type_name, buf, sizeof(buf));
    if (!t) return 0;
    return strcmp(t, "Float") == 0 || strcmp(t, "Float32") == 0 ||
           strcmp(t, "f32") == 0 || strcmp(t, "float") == 0;
}

static int mc_type_name_is_float64(const char *type_name) {
    char buf[128];
    const char *t = mc_unwrap_type_text(type_name, buf, sizeof(buf));
    if (!t) return 0;
    return strcmp(t, "Double") == 0 || strcmp(t, "Float64") == 0 ||
           strcmp(t, "f64") == 0 || strcmp(t, "double") == 0;
}

static int mc_type_name_is_signed_int(const char *type_name) {
    char buf[128];
    const char *t = mc_unwrap_type_text(type_name, buf, sizeof(buf));
    if (!t) return 0;
    return strcmp(t, "Int8") == 0 || strcmp(t, "Int16") == 0 ||
           strcmp(t, "Int32") == 0 || strcmp(t, "Int64") == 0 ||
           strcmp(t, "i8") == 0 || strcmp(t, "i16") == 0 ||
           strcmp(t, "i32") == 0 || strcmp(t, "i64") == 0;
}

static McScalarClass mc_scalar_class_from_type_name(const char *type_name) {
    char buf[128];
    const char *t;
    if (!type_name) return MC_SC_UNKNOWN;
    t = mc_unwrap_type_text(type_name, buf, sizeof(buf));
    if (!t) return MC_SC_UNKNOWN;
    if (mc_type_name_is_float32(t)) return MC_SC_F32;
    if (mc_type_name_is_float64(t)) return MC_SC_F64;
    if (mc_type_name_is_signed_int(t)) return MC_SC_SINT;
    if (strcmp(t, "UInt8") == 0 || strcmp(t, "UInt16") == 0 ||
        strcmp(t, "UInt32") == 0 || strcmp(t, "UInt64") == 0 ||
        strcmp(t, "u8") == 0 || strcmp(t, "u16") == 0 ||
        strcmp(t, "u32") == 0 || strcmp(t, "u64") == 0 ||
        strcmp(t, "PhysAddr") == 0 || strcmp(t, "VirtAddr") == 0 ||
        strncmp(t, "ptr<", 4) == 0 || strncmp(t, "view<", 5) == 0 ||
        strncmp(t, "[*]", 3) == 0 || strncmp(t, "reg<", 4) == 0 ||
        strncmp(t, "port<", 5) == 0 || t[0] == '*' || t[0] == '[')
        return MC_SC_UINT;
    if (strcmp(t, "Bool") == 0 || strcmp(t, "bool") == 0) return MC_SC_BOOL;
    return MC_SC_UNKNOWN;
}

/* Static class of an expression, recursing through unary/binary nodes so a
 * compound right-hand side is classified from its real operands rather than
 * from the node kind. */
static McScalarClass mc_expr_scalar_class(McCtx *ctx, ASTNode *expr) {
    if (!ctx || !expr) return MC_SC_UNKNOWN;
    switch (expr->type) {
        case AST_LITERAL:
            if (expr->data.literal.is_string) return MC_SC_UINT;
            if (expr->data.literal.is_float) return MC_SC_F64;
            return MC_SC_SINT;      /* integer literals are signed 64-bit */
        case AST_IDENT: {
            const char *n = expr->data.ident.name;
            McSymbol *sym;
            if (!n) return MC_SC_UNKNOWN;
            sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, n);
            if (!sym) sym = mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, n);
            if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, n);
            if (sym && sym->type_name) return mc_scalar_class_from_type_name(sym->type_name);
            return MC_SC_UNKNOWN;
        }
        case AST_ACCESS:
            return mc_scalar_class_from_type_name(mc_access_runtime_type_name(ctx, expr));
        case AST_REFERENCE:
            return MC_SC_UINT;      /* a pointer */
        case AST_TYPECAST:
            if (expr->data.typecast.target_type &&
                expr->data.typecast.target_type->type == AST_TYPE) {
                return mc_scalar_class_from_type_name(
                    expr->data.typecast.target_type->data.type.name);
            }
            return MC_SC_UNKNOWN;
        case AST_UNARY_OP: {
            const char *op = expr->data.unary_op.op;
            if (strcmp(op, "&") == 0) return MC_SC_UINT;
            if (strcmp(op, "!") == 0) return MC_SC_BOOL;
            if (strcmp(op, "*") == 0) {
                /* The class of `*p` lives in the pointee type; falling back to
                 * UNKNOWN keeps the caller's default (unsigned) for pointers
                 * whose pointee type is not nameable. */
                const char *t = mc_static_type_name(ctx, expr->data.unary_op.operand);
                char buf[128];
                const char *inner;
                if (!t) return MC_SC_UNKNOWN;
                t = mc_unwrap_type_text(t, buf, sizeof(buf));
                if (!t) return MC_SC_UNKNOWN;
                if (strncmp(t, "ptr<", 4) == 0) inner = t + 4;
                else if (strncmp(t, "view<", 5) == 0) inner = t + 5;
                else if (strncmp(t, "[*]", 3) == 0) inner = t + 3;
                else if (t[0] == '*') inner = t + 1;
                else return MC_SC_UNKNOWN;
                {
                    const char *end = mc_matching_gt(inner);
                    size_t len = (end && end > inner) ? (size_t)(end - inner) : strlen(inner);
                    char elem[128];
                    if (len == 0 || len >= sizeof(elem)) return MC_SC_UNKNOWN;
                    memcpy(elem, inner, len);
                    elem[len] = '\0';
                    return mc_scalar_class_from_type_name(elem);
                }
            }
            return mc_expr_scalar_class(ctx, expr->data.unary_op.operand);
        }
        case AST_BINARY_OP: {
            const char *op = expr->data.binary_op.op;
            McScalarClass l, r;
            int have_f = 0, fw = 0, have_u = 0, have_s = 0;
            if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
                strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
                strcmp(op, ">") == 0 || strcmp(op, ">=") == 0 ||
                strcmp(op, "&&") == 0 || strcmp(op, "||") == 0)
                return MC_SC_BOOL;
            if (strcmp(op, "??") == 0)
                return mc_expr_scalar_class(ctx, expr->data.binary_op.left);
            l = mc_expr_scalar_class(ctx, expr->data.binary_op.left);
            r = mc_expr_scalar_class(ctx, expr->data.binary_op.right);
            if (l == MC_SC_F32 || l == MC_SC_F64) { have_f = 1; fw = (l == MC_SC_F64) ? 8 : 4; }
            if (r == MC_SC_F32 || r == MC_SC_F64) { have_f = 1; if ((r == MC_SC_F64 ? 8 : 4) > fw) fw = 8; }
            if (have_f) return (fw == 4) ? MC_SC_F32 : MC_SC_F64;
            if (l == MC_SC_UINT || l == MC_SC_BOOL || r == MC_SC_UINT || r == MC_SC_BOOL) have_u = 1;
            if (l == MC_SC_SINT || r == MC_SC_SINT) have_s = 1;
            if (have_u) return MC_SC_UINT;
            if (have_s) return MC_SC_SINT;
            return MC_SC_UNKNOWN;
        }
        case AST_CALL: {
            /* `cast<T>(x)` / `ptr<T>(x)` / `view<T>(x)` carry their type in the
             * callee spelling.  Ordinary calls stay UNKNOWN (the signature table
             * is not consulted here). */
            const char *callee = (expr->data.call.func && expr->data.call.func->type == AST_IDENT)
                                     ? expr->data.call.func->data.ident.name : NULL;
            const char *lt, *gt;
            size_t len;
            char buf[128];
            if (!callee) return MC_SC_UNKNOWN;
            /* `win/call<T>` / `darwin/call<T>` denote a T result: the typed
             * form has already moved the C ABI's xmm0/d0 bits into RAX, so the
             * expression *is* a T value and must not be converted again. */
            if (mc_builtin_call_is(callee, "win/call") ||
                mc_builtin_call_is(callee, "darwin/call")) {
                McScalarClass builtin_result =
                    mc_builtin_call_result_class(callee,
                                                 callee[0] == 'w' ? "win/call" : "darwin/call");
                if (builtin_result != MC_SC_UNKNOWN) return builtin_result;
                /* Plain form: an integer result (the raw RAX/X0 value). */
            }
            if (strncmp(callee, "cast<", 5) != 0 &&
                strncmp(callee, "ptr<", 4) != 0 &&
                strncmp(callee, "view<", 5) != 0) {
                /* Ordinary call: its declared return type decides the class
                 * (`print(f())` must know f returns a Double). */
                const McFuncSig *sig = mc_find_func_sig(ctx, callee);
                return (sig && sig->return_type)
                           ? mc_scalar_class_from_type_name(sig->return_type)
                           : MC_SC_UNKNOWN;
            }
            lt = strchr(callee, '<');
            gt = lt ? strrchr(callee, '>') : NULL;
            if (!lt || !gt || gt <= lt + 1) return MC_SC_UNKNOWN;
            len = (size_t)(gt - lt - 1);
            if (len >= sizeof(buf)) return MC_SC_UNKNOWN;
            memcpy(buf, lt + 1, len);
            buf[len] = '\0';
            return mc_scalar_class_from_type_name(buf);
        }
        default:
            return MC_SC_UNKNOWN;
    }
}

/* Width in bytes of the floating-point representation of `expr`, or 0 when the
 * expression is not floating point. */
static int mc_expr_float_width(McCtx *ctx, ASTNode *expr) {
    McScalarClass c = mc_expr_scalar_class(ctx, expr);
    if (c == MC_SC_F32) return 4;
    if (c == MC_SC_F64) return 8;
    return 0;
}

/* Signedness of an operation from its two operand classes: unsigned wins over
 * signed (usual arithmetic conversions); an unnameable operand does not vote. */
static int mc_scalar_op_signedness(McScalarClass lc, McScalarClass rc) {
    if (lc == MC_SC_UINT || lc == MC_SC_BOOL || rc == MC_SC_UINT || rc == MC_SC_BOOL) return 0;
    return (lc == MC_SC_SINT || rc == MC_SC_SINT);
}

/* Is this assignment operator a compound one?  ("=" is the only plain one.) */
static int mc_assignment_op_is_compound(const ASTNode *stmt) {
    const char *op;
    if (!stmt || stmt->type != AST_ASSIGNMENT) return 0;
    op = stmt->data.assignment.op;
    return op[0] != '\0' && !(op[0] == '=' && op[1] == '\0');
}

/* ============================================================================
 * SD-1 -- the static type of an expression, without emitting any code.
 *
 * `mc_expr_runtime_type_name` above answers the same question for the *runtime
 * type inference* callers and falls back to "UInt64" for everything it does not
 * model (notably `&x` and `cast<...>(x)` call syntax).  A width decision must not
 * be allowed to silently default to 64 bits, so this query returns NULL when the
 * type is not knowable and the caller decides explicitly what to do.
 *
 * Returns a pointer into a single static buffer for the composite cases, so the
 * result is only valid until the next call -- every caller below consumes it
 * immediately.
 * ========================================================================= */
static const char *mc_static_type_name(McCtx *ctx, ASTNode *expr) {
    static char buf[256];
    if (!ctx || !expr) return NULL;
    switch (expr->type) {
        case AST_IDENT: {
            const char *n = expr->data.ident.name;
            McSymbol *sym;
            if (!n) return NULL;
            sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, n);
            if (!sym) sym = mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, n);
            if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, n);
            return (sym && sym->type_name) ? sym->type_name : NULL;
        }
        case AST_TYPECAST:
            if (expr->data.typecast.target_type &&
                expr->data.typecast.target_type->type == AST_TYPE) {
                return expr->data.typecast.target_type->data.type.name;
            }
            return NULL;
        case AST_CALL: {
            const char *callee = (expr->data.call.func && expr->data.call.func->type == AST_IDENT)
                                     ? expr->data.call.func->data.ident.name : NULL;
            const char *lt, *gt;
            size_t len;
            if (!callee) return NULL;
            /* `cast<T>(x)` has type T (the text inside cast<>).  `ptr<T>(x)` and
             * `view<T>(x)` are call-shaped *pointer* casts: their type is the
             * whole `ptr<T>` / `view<T>`, NOT T.  Returning the inner text here made
             * `ptr<UInt16>(p)[i]` untyped while `cast<ptr<UInt16>>(p)[i]` was typed,
             * so the two spellings of the same access diverged. */
            if (strncmp(callee, "ptr<", 4) == 0 || strncmp(callee, "view<", 5) == 0) {
                return callee;
            }
            if (strncmp(callee, "cast<", 5) != 0) {
                const McFuncSig *sig = mc_find_func_sig(ctx, callee);
                return (sig && sig->return_type) ? sig->return_type : NULL;
            }
            lt = strchr(callee, '<');
            gt = lt ? strrchr(callee, '>') : NULL;
            if (!lt || !gt || gt <= lt + 1) return NULL;
            len = (size_t)(gt - lt - 1);
            if (len >= sizeof(buf)) return NULL;
            memcpy(buf, lt + 1, len);
            buf[len] = '\0';
            return buf;
        }
        case AST_ACCESS:
            return mc_access_runtime_type_name(ctx, expr);
        case AST_REFERENCE: {
            /* `&x` has type `ptr<T>` where T is the static type of x.  This is
             * exactly the shape `let p = &g/keybd/upcall/ring` produces; losing
             * it made `p\field` fall through to the offset-0 fallback. */
            const char *inner = mc_static_type_name(ctx, expr->data.reference.operand);
            if (!inner || inner[0] == '\0') return NULL;
            if (strncmp(inner, "ptr<", 4) == 0 || strncmp(inner, "view<", 5) == 0) return NULL;
            snprintf(buf, sizeof(buf), "ptr<%s>", inner);
            return buf;
        }
        default:
            return NULL;
    }
}

/* ============================================================================
 * SD-1 -- the width, in bytes, of the *scalar* a pointer expression points at.
 *
 * Returns 0 for anything that is not a pointer to a narrow scalar, which means
 * "keep the historical 64-bit load" (UInt64 pointers, pointers to aggregates,
 * pointers whose type the compiler cannot name).  The point is that the narrow
 * scalars -- the only case where a 64-bit load silently reads a neighbour -- are
 * never allowed to fall through to that default.
 * ========================================================================= */
static uint32_t mc_deref_scalar_width(McCtx *ctx, ASTNode *operand) {
    const char *t = mc_static_type_name(ctx, operand);
    const char *start;
    const char *end;
    size_t len;
    char elem[256];
    char unwrapped[256];
    if (!t) return 0;
    /* CR-6: unwrap `cast<...>` as a *balanced* wrapper and close the pointer
     * bracket with its own match.  The old `t += 5` + `strrchr(start,'>')` pair
     * kept the trailing `>` of `cast<ptr<UInt16>>` inside the element name
     * ("UInt16>"), so no scalar ever matched and the deref width stayed unknown
     * (`*(cast<ptr<UInt16>>(p))` then read whatever the fallback width was). */
    t = mc_unwrap_type_text(t, unwrapped, sizeof(unwrapped));
    if (!t) return 0;
    if (strncmp(t, "ptr<", 4) == 0) start = t + 4;
    else if (strncmp(t, "view<", 5) == 0) start = t + 5;
    else if (strncmp(t, "[*]", 3) == 0) start = t + 3;
    else if (t[0] == '*') start = t + 1;
    else return 0;
    if (strncmp(t, "[*]", 3) == 0) {
        /* `[*]T` has no closing bracket: the element name is the rest. */
        end = NULL;
    } else {
        end = mc_matching_gt(start);
    }
    len = (end && end > start) ? (size_t)(end - start) : strlen(start);
    if (len == 0 || len >= sizeof(elem)) return 0;
    memcpy(elem, start, len);
    elem[len] = '\0';
    /* Only scalar names are narrowed.  A pointer to an aggregate must keep the
     * old behaviour; `mc_type_size_from_name` would otherwise answer with the
     * aggregate's size and change unrelated code. */
    if (strcmp(elem, "UInt8") == 0 || strcmp(elem, "Int8") == 0 ||
        strcmp(elem, "u8") == 0 || strcmp(elem, "i8") == 0) return 1;
    if (strcmp(elem, "UInt16") == 0 || strcmp(elem, "Int16") == 0 ||
        strcmp(elem, "u16") == 0 || strcmp(elem, "i16") == 0) return 2;
    if (strcmp(elem, "UInt32") == 0 || strcmp(elem, "Int32") == 0 ||
        strcmp(elem, "u32") == 0 || strcmp(elem, "i32") == 0) return 4;
    return 0;
}

/* Pointee type name of a pointer-valued expression, or NULL.  Used by the
 * dereference emitters to sign-extend `*p` when p points at Int8/Int16/Int32:
 * a zero-extended narrow load turns -1 into 255/65535/4294967295. */
static const char *mc_pointer_pointee_name(McCtx *ctx, ASTNode *operand) {
    static char buf[256];
    char unwrapped[256];
    const char *t = mc_static_type_name(ctx, operand);
    const char *start;
    const char *end;
    size_t len;
    if (!t) return NULL;
    t = mc_unwrap_type_text(t, unwrapped, sizeof(unwrapped));
    if (!t) return NULL;
    if (strncmp(t, "ptr<", 4) == 0) start = t + 4;
    else if (strncmp(t, "view<", 5) == 0) start = t + 5;
    else if (strncmp(t, "[*]", 3) == 0) start = t + 3;
    else if (t[0] == '*') start = t + 1;
    else return NULL;
    if (strncmp(t, "[*]", 3) == 0) end = NULL;
    else end = mc_matching_gt(start);
    len = (end && end > start) ? (size_t)(end - start) : strlen(start);
    if (len == 0 || len >= sizeof(buf)) return NULL;
    memcpy(buf, start, len);
    buf[len] = '\0';
    return buf;
}

/* ============================================================================
 * SD-3 -- the type of `&x`, or NULL when x's type is not knowable.
 *
 * The local-declaration inference for `let p = &x` only consulted the LOCAL
 * symbol table, so `let ring = &g/keybd/upcall/ring` (a global) produced a local
 * with no type at all.  `ring\consume` then fell through to the silent offset-0
 * fallback and read `abi` (offset 0) instead of `consume` (offset 0x18).  The
 * lookup below goes local -> const -> global, so the pointer keeps its type.
 *
 * The result points into a static buffer; `mc_add_symbol` strdups it, so it does
 * not need to outlive the call.
 * ========================================================================= */
static const char *mc_reference_type_name(McCtx *ctx, ASTNode *ref) {
    static char buf[256];
    const char *inner;
    if (!ctx || !ref || ref->type != AST_REFERENCE) return NULL;
    inner = mc_static_type_name(ctx, ref->data.reference.operand);
    if (!inner || inner[0] == '\0') return NULL;
    snprintf(buf, sizeof(buf), "ptr<%s>", inner);
    return buf;
}

/* Emit the load of `*RAX` at exactly `width` bytes (zero-extending into RAX).
 * width == 0 or 8 keeps the historical `mov rax, [rax]`. */static int mc_emit_deref_load(McCtx *ctx, uint32_t width) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        if (width == 1) return mc_emit_a64_insn(&ctx->code, a64_insn_ldrb_imm(0, 0, 0));
        if (width == 2) return mc_emit_a64_insn(&ctx->code, a64_insn_ldrh_imm(0, 0, 0));
        return mc_emit_a64_memop_disp(ctx, 1, 0, 0, 0, (width == 4) ? 4 : 8);
    }
    if (width == 1) {
        /* movzx eax, byte [rax] = 0F B6 00 */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xB6) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0x00);
    }
    if (width == 2) {
        /* movzx eax, word [rax] = 0F B7 00 */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xB7) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0x00);
    }
    if (width == 4) {
        /* mov eax, [rax] = 8B 00 (writing EAX zero-extends into RAX) */
        if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0x00);
    }
    /* REX.W mov rax, [rax] = 48 8B 00 */
    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x8B) != 0) return -1;
    return mc_emit_u8(&ctx->code, 0x00);
}

/* SD-1 -- narrow-width return truncation.
 *
 * `return *p` in a function declared `: UInt32` must hand back 32 bits, whatever
 * width the expression happened to be materialised at.  This is the second half
 * of the Mem/LoadU32 defect: the caller (`Mem/LoadU32(mt + 0x08) as UInt64`) had
 * no way to recover the neighbour 4 bytes, so the truncation must happen in the
 * callee, where the declared width is known.
 *
 * Only the narrow integer widths truncate; `Bool` is deliberately excluded (its
 * emitter already normalises to 0/1, and truncating an arbitrary non-zero value
 * to AL could turn "true" into "false"). */
static int mc_emit_truncate_acc_to_type(McCtx *ctx, const char *type_name) {
    const char *t;
    if (!ctx || !type_name) return 0;
    if (mc_is_aarch64(ctx)) return 0;   /* W-register writes zero-extend; see docs */
    t = mc_trim_type_prefixes(type_name);
    if (strcmp(t, "Int8") == 0 || strcmp(t, "i8") == 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
            mc_emit_u8(&ctx->code, 0xBE) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        return 0;                                     /* movsx rax, al */
    }
    if (strcmp(t, "UInt8") == 0 || strcmp(t, "u8") == 0) {
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xB6) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0xC0);          /* movzx eax, al */
    }
    if (strcmp(t, "Int16") == 0 || strcmp(t, "i16") == 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
            mc_emit_u8(&ctx->code, 0xBF) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        return 0;                                     /* movsx rax, ax */
    }
    if (strcmp(t, "UInt16") == 0 || strcmp(t, "u16") == 0) {
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xB7) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0xC0);          /* movzx eax, ax */
    }
    if (strcmp(t, "Int32") == 0 || strcmp(t, "i32") == 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x63) != 0 ||
            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        return 0;                                     /* movsxd rax, eax */
    }
    if (strcmp(t, "UInt32") == 0 || strcmp(t, "u32") == 0) {
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0xC0);          /* mov eax, eax */
    }
    return 0;
}

static int mc_emit_print_u64_hex_runtime(McCtx *ctx, McPrintMode mode, ASTNode *expr) {
    int i;
    static const uint8_t hex_digits[] = "0123456789ABCDEF";
    if (!ctx || !expr || !mc_is_x64(ctx) || mode == MC_PRINT_MODE_UEFI) return -1;
    if (mc_emit_expr(ctx, expr) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* sub rsp, 0x20 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x3C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0) return -1; /* lea rdi, [rsp] */
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, '0') != 0) return -1; /* mov byte [rdi], '0' */
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x47) != 0 ||
        mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 'x') != 0) return -1; /* mov byte [rdi+1], 'x' */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x77) != 0 || mc_emit_u8(&ctx->code, 0x02) != 0) return -1; /* lea rsi, [rdi+2] */
    if (mc_emit_inline_blob_and_lea_reg(ctx, hex_digits, sizeof(hex_digits) - 1, 1) != 0) return -1; /* lea rcx, [digits] */

    for (i = 0; i < 16; i++) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
            mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov rdx, rax */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0 ||
            mc_emit_u8(&ctx->code, 0xEA) != 0 || mc_emit_u8(&ctx->code, 0x3C) != 0) return -1; /* shr rdx, 60 */
        if (mc_emit_u8(&ctx->code, 0x8A) != 0 || mc_emit_u8(&ctx->code, 0x14) != 0 ||
            mc_emit_u8(&ctx->code, 0x11) != 0) return -1; /* mov dl, [rcx+rdx] */
        if (mc_emit_u8(&ctx->code, 0x88) != 0 || mc_emit_u8(&ctx->code, 0x16) != 0) return -1; /* mov [rsi], dl */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
            mc_emit_u8(&ctx->code, 0xC6) != 0) return -1; /* inc rsi */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0 ||
            mc_emit_u8(&ctx->code, 0xE0) != 0 || mc_emit_u8(&ctx->code, 0x04) != 0) return -1; /* shl rax, 4 */
    }

    if (mc_emit_u8(&ctx->code, 0xBE) != 0 || mc_emit_u32(&ctx->code, 18) != 0) return -1; /* mov esi, 18 */
    if (mode == MC_PRINT_MODE_EXE_PORTAL) {
        if (mc_emit_exe_portal_print_call(ctx) != 0) return -1;
    } else if (mode == MC_PRINT_MODE_WSYS_DBGPRINT) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
            mc_emit_u8(&ctx->code, 0xF9) != 0) return -1; /* mov rcx, rdi */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* sub rsp, 0x20 */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
            mc_emit_u8(&ctx->code, 0x05) != 0 || mc_emit_u32(&ctx->code, WSYS_IAT_MARK_DBGPRINT) != 0) return -1; /* mov rax, [rip+iat] */
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* call rax */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* add rsp, 0x20 */
    } else if (mode == MC_PRINT_MODE_RAW) {
        if (mc_emit_raw_print_call(ctx) != 0) return -1;
    } else {
        if (mc_emit_syscall_print_call(ctx) != 0) return -1;
    }
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* add rsp, 0x20 */
    return 0;
}

static int mc_emit_print_u64_dec_runtime(McCtx *ctx, McPrintMode mode, ASTNode *expr) {
    int l_loop, l_done, l_is_zero;
    if (!ctx || !expr || !mc_is_x64(ctx) || mode == MC_PRINT_MODE_UEFI) return -1;
    if (mc_emit_expr(ctx, expr) != 0) return -1;
    /* Signed types print their sign.  The magnitude is kept on the stack across
     * the compile-time "-" print (RAW mode clobbers AL).  INT64_MIN negates to
     * itself, whose unsigned magnitude is exactly 2^63 -- correct. */
    if (mc_expr_scalar_class(ctx, expr) == MC_SC_SINT) {
        int l_pos = mc_new_label(ctx);
        if (l_pos < 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;              /* test rax,rax */
        if (mc_emit_x86_jcc_label(ctx, 0x09 /* JNS */, l_pos) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;              /* push rax */
        if (mc_emit_print_text(ctx, mode, "-") != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x58) != 0) return -1;              /* pop rax */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
            mc_emit_u8(&ctx->code, 0xD8) != 0) return -1;              /* neg rax */
        if (mc_bind_label(ctx, l_pos) != 0) return -1;
    }

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x28) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x7C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 30) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, 0x00) != 0) return -1;

    l_loop = mc_new_label(ctx);
    l_done = mc_new_label(ctx);
    l_is_zero = mc_new_label(ctx);

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;
    if (mc_emit_jz_label(ctx, l_is_zero) != 0) return -1;

    if (mc_bind_label(ctx, l_loop) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;
    if (mc_emit_jz_label(ctx, l_done) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x31) != 0 ||
        mc_emit_u8(&ctx->code, 0xD2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0xC2) != 0 || mc_emit_u32(&ctx->code, 10) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
        mc_emit_u8(&ctx->code, 0xF2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x80) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0 ||
        mc_emit_u8(&ctx->code, '0') != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xCF) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x88) != 0 || mc_emit_u8(&ctx->code, 0x17) != 0) return -1;

    if (mc_emit_jmp_label(ctx, l_loop) != 0) return -1;

    if (mc_bind_label(ctx, l_is_zero) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xCF) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, '0') != 0) return -1;

    if (mc_bind_label(ctx, l_done) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xFE) != 0) return -1;
    
    if (mc_emit_strlen_rdi_to_rsi(ctx) != 0) return -1;

    if (mode == MC_PRINT_MODE_EXE_PORTAL) {
        if (mc_emit_exe_portal_print_call(ctx) != 0) return -1;
    } else if (mode == MC_PRINT_MODE_WSYS_DBGPRINT) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
            mc_emit_u8(&ctx->code, 0xF1) != 0) return -1; /* mov rcx, rsi */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* sub rsp, 0x20 */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
            mc_emit_u8(&ctx->code, 0x05) != 0 || mc_emit_u32(&ctx->code, WSYS_IAT_MARK_DBGPRINT) != 0) return -1; /* mov rax, [rip+iat] */
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* call rax */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* add rsp, 0x20 */
    } else if (mode == MC_PRINT_MODE_RAW) {
        if (mc_emit_raw_print_call(ctx) != 0) return -1;
    } else {
        if (mc_emit_syscall_print_call(ctx) != 0) return -1;
    }

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x28) != 0) return -1;

    return 0;
}

/* 前向声明 AArch64 运行时数字打印函数 */
static int mc_emit_print_u64_hex_runtime_a64(McCtx *ctx, McPrintMode mode, ASTNode *expr);
static int mc_emit_print_u64_dec_runtime_a64(McCtx *ctx, McPrintMode mode, ASTNode *expr);

static int mc_emit_print_u64_hex_runtime_a64(McCtx *ctx, McPrintMode mode, ASTNode *expr) {
    if (!ctx || !expr || !mc_is_aarch64(ctx)) return -1;

    /* 1. 计算要打印的值，并将结果载入 X0 */
    if (mc_emit_expr(ctx, expr) != 0) return -1;

    /* 2. 申请 32 字节的 16 字节对齐栈空间用于格式化缓冲区 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, 32)) != 0) return -1;

    /* 3. 构造 "0x" 物理前缀并写入缓冲区头部 */
    if (mc_emit_a64_load_imm_reg(ctx, 9, '0') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 31, 0)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, 'x') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 31, 1)) != 0) return -1;

    /* 4. 写入 null 终止符于缓冲区末尾 [SP, #18] */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(31, 31, 18)) != 0) return -1;

    /* 5. 循环移位提取 16 个半字节进行十六进制物理转换 */
    if (mc_emit_a64_move_reg(ctx, 10, 0) != 0) return -1;              /* X10 = 待转换的 X0 副本 */
    if (mc_emit_a64_load_imm_reg(ctx, 11, 16) != 0) return -1;          /* X11 = 循环计数器 16 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(12, 31, 17)) != 0) return -1; /* X12 = 缓冲区写入起点指针 (SP + 17, 自右向左写入) */

    size_t loop_start = ctx->code.size;
    /* a64_insn_ubfx_reg(13, 10, 0, 4) -> 提取 X10 低 4 位到 X13 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ubfx_reg(13, 10, 0, 4)) != 0) return -1;
    /* 0xF10029BF -> CMP X13, #10 (SUBS XZR, X13, #10) */
    if (mc_emit_u32(&ctx->code, 0xF10029BFu) != 0) return -1;
    /* a64_insn_b_cond(11, 3) -> B.LT (跳转 3 条指令到 +12 字节处的数字转换分支) */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_b_cond(11, 3)) != 0) return -1;
    /* 字母分支 (A-F): X13 = X13 + 55 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(13, 13, 55)) != 0) return -1;
    /* B +8 (跳过数字分支，跳转 2 条指令) */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_b(2)) != 0) return -1;
    /* 数字分支 (0-9): X13 = X13 + 48 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(13, 13, 48)) != 0) return -1;
    /* 0x381FF58D -> STRB W13, [X12], #-1 (后自减写入字节) */
    if (mc_emit_u32(&ctx->code, 0x381FF58Du) != 0) return -1;
    /* LSR X10, X10, #4 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_lsr_imm(10, 10, 4)) != 0) return -1;
    /* 0xF100056B -> SUBS X11, X11, #1 (自减计数器并置标志位) */
    if (mc_emit_u32(&ctx->code, 0xF100056Bu) != 0) return -1;
    /* B.NE loop_start (向上跳转 9 个指令字回到循环首) */
    int64_t disp_words = (int64_t)loop_start - (int64_t)ctx->code.size;
    int32_t offset = (int32_t)(disp_words / 4);
    if (mc_emit_a64_insn(&ctx->code, a64_insn_b_cond(1, offset)) != 0) return -1;

    /* 6. 将准备好的缓冲区头指针 (SP) 载入 X0 作为打印入口参数 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(0, 31, 0)) != 0) return -1;

    /* 7. 调用底层的推流逻辑 */
    if (mc_emit_print_buffer(ctx, mode, NULL, 0) != 0) return -1;

    /* 8. 回收栈空间并返回 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, 32)) != 0) return -1;
    return 0;
}

static int mc_emit_print_u64_dec_runtime_a64(McCtx *ctx, McPrintMode mode, ASTNode *expr) {
    if (!ctx || !expr || !mc_is_aarch64(ctx)) return -1;

    /* 1. 评估表达式值并装载到 X0 */
    if (mc_emit_expr(ctx, expr) != 0) return -1;
    /* Signed types print their sign; X0 is saved across the "-" print. */
    if (mc_expr_scalar_class(ctx, expr) == MC_SC_SINT) {
        int l_pos = mc_new_label(ctx);
        if (l_pos < 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(0)) != 0) return -1;
        if (mc_emit_a64_bcond_label(ctx, 5 /* PL */, l_pos) != 0) return -1;
        if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
        if (mc_emit_print_text(ctx, mode, "-") != 0) return -1;
        if (mc_emit_a64_pop_reg(ctx, 0) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_neg_reg(0, 0)) != 0) return -1;
        if (mc_bind_label(ctx, l_pos) != 0) return -1;
    }

    /* 2. 申请 32 字节的栈缓冲区用于十进制数位切分 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, 32)) != 0) return -1;

    /* 3. 在 [SP, #20] 写入 null 终止符 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(31, 31, 20)) != 0) return -1;

    /* 4. 建立十进制除法状态寄存器 */
    if (mc_emit_a64_move_reg(ctx, 10, 0) != 0) return -1;              /* X10 = 被除数 (X0 副本) */
    if (mc_emit_a64_load_imm_reg(ctx, 11, 10) != 0) return -1;          /* X11 = 除数 10 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(12, 31, 19)) != 0) return -1; /* X12 = 缓冲区末位写入指针 (SP + 19) */

    size_t loop_start = ctx->code.size;
    /* UDIV X13, X10, X11 -> X13 = 商 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_udiv_reg(13, 10, 11)) != 0) return -1;
    /* MSUB X15, X13, X11, X10 -> X15 = 余数 = X10 - X13 * X11 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_msub_reg(15, 10, 13, 11)) != 0) return -1;
    /* X15 = X15 + 48 ('0') */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(15, 15, 48)) != 0) return -1;
    /* 0x381FF58F -> STRB W15, [X12], #-1 */
    if (mc_emit_u32(&ctx->code, 0x381FF58Fu) != 0) return -1;
    /* X10 = X13 (更新被除数为商) */
    if (mc_emit_a64_move_reg(ctx, 10, 13) != 0) return -1;
    /* CMP X10, #0 (SUBS XZR, X10, #0) */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(10)) != 0) return -1;
    /* B.NE loop_start (若商不为零则继续循环，向上偏置 6 个指令字) */
    int64_t disp_words = (int64_t)loop_start - (int64_t)ctx->code.size;
    int32_t offset = (int32_t)(disp_words / 4);
    if (mc_emit_a64_insn(&ctx->code, a64_insn_b_cond(1, offset)) != 0) return -1;

    /* 5. 最终计算有效字符串的首地址：X0 = X12 + 1 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(0, 12, 1)) != 0) return -1;

    /* 6. 执行打印推流 */
    if (mc_emit_print_buffer(ctx, mode, NULL, 0) != 0) return -1;

    /* 7. 回收栈空间并返回 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, 32)) != 0) return -1;
    return 0;
}

static int mc_emit_print_double_runtime(McCtx *ctx, McPrintMode mode);

static int mc_emit_print_expr_runtime(McCtx *ctx, McPrintMode mode, ASTNode *expr) {
    const char *type_name;
    if (!ctx || !expr) return -1;

    {
        int fwidth = mc_expr_float_width(ctx, expr);
        if (fwidth) {
            if (mc_emit_expr(ctx, expr) != 0) return -1;
            /* The formatter consumes a binary64.  A binary32 value must be
             * widened first: its 32 bits are NOT a valid double bit pattern (a
             * denormal-looking double made the normalisation loop underflow to
             * zero and spin forever -- found by actually running the aarch64
             * image). */
            if (fwidth == 4 &&
                mc_emit_coerce_acc_to_type(ctx, MC_SC_F32, "Double") != 0) return -1;
            return mc_emit_print_double_runtime(ctx, mode);
        }
    }

    type_name = mc_expr_runtime_type_name(ctx, expr);
    
    if (mc_is_aarch64(ctx)) {
        if (type_name && (strstr(type_name, "ptr<") != NULL || strstr(type_name, "[") != NULL)) {
            if (strstr(type_name, "UInt8") != NULL || strstr(type_name, "Int8") != NULL) {
                /* 字符串变量处理 (AArch64) */
                if (mc_emit_expr(ctx, expr) != 0) return -1; /* 结果在 X0 */
                if (mode == MC_PRINT_MODE_WSYS_DBGPRINT) {
                    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, 16)) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code, 0x90000009u) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code, 0xF9400129u) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code, 0xD63F0120u) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code, 0x14000003u) != 0) return -1;
                    if (mc_emit_u32(&ctx->code, WSYS_IAT_MARK_DBGPRINT) != 0) return -1;
                    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, 16)) != 0) return -1;
                    return 0;
                }
                return -1;
            }
            return mc_emit_print_u64_hex_runtime_a64(ctx, mode, expr);
        }
        if (type_name && strstr(type_name, "Addr") != NULL) {
            return mc_emit_print_u64_hex_runtime_a64(ctx, mode, expr);
        }
        return mc_emit_print_u64_dec_runtime_a64(ctx, mode, expr);
    }

    if (type_name && (strstr(type_name, "ptr<") != NULL || strstr(type_name, "[") != NULL)) {
        if (strstr(type_name, "UInt8") != NULL || strstr(type_name, "Int8") != NULL) {
            /* 字符串变量处理 (x86-64) */
            if (mc_emit_expr(ctx, expr) != 0) return -1;
            if (ctx->machine_bits == 16) {
                if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC6) != 0) return -1; /* mov si, ax */
            } else if (ctx->machine_bits == 32) {
                if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0) return -1; /* mov edi, eax */
            } else {
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0) return -1; /* mov rdi, rax */
            }
            if (mc_emit_strlen_rdi_to_rsi(ctx) != 0) return -1;
            
            if (mode == MC_PRINT_MODE_EXE_PORTAL) {
                return mc_emit_exe_portal_print_call(ctx);
            } else if (mode == MC_PRINT_MODE_WSYS_DBGPRINT) {
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
                    mc_emit_u8(&ctx->code, 0xF9) != 0) return -1; /* mov rcx, rdi */
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
                    mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* sub rsp, 0x20 */
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
                    mc_emit_u8(&ctx->code, 0x05) != 0 || mc_emit_u32(&ctx->code, WSYS_IAT_MARK_DBGPRINT) != 0) return -1; /* mov rax, [rip+iat] */
                if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* call rax */
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
                    mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* add rsp, 0x20 */
                return 0;
            } else if (mode == MC_PRINT_MODE_RAW) {
                return mc_emit_raw_print_call(ctx);
            } else {
                return mc_emit_syscall_print_call(ctx);
            }
        }
        return mc_emit_print_u64_hex_runtime(ctx, mode, expr);
    }
    if (type_name && strstr(type_name, "Addr") != NULL) {
        return mc_emit_print_u64_hex_runtime(ctx, mode, expr);
    }
    
    /* 默认情况：将无法明确识别的类型（包括由于 AST 推导缺陷变成函数名的类型）全作为无符号十进制数打印 */
    return mc_emit_print_u64_dec_runtime(ctx, mode, expr);
}

static int mc_emit_exe_portal_entry(McCtx *ctx, const char *target_name) {
    if (!ctx || !target_name || !mc_is_x64(ctx)) return -1;

    ctx->entry_point = (uint64_t)ctx->code.size;

    if (mc_emit_u8(&ctx->code, 0x55) != 0) return -1; /* push rbp */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xE5) != 0) return -1; /* mov rbp, rsp */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x81) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u32(&ctx->code, EXE_PORTAL_STACK_FRAME_SIZE) != 0) return -1; /* sub rsp, frame */
    if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x65) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* lea r12, [rbp-0x40] */

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
        mc_emit_u32(&ctx->code, EXE_PORTAL_IAT_MARK_NTWRITEFILE) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x04) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x05) != 0 ||
        mc_emit_u32(&ctx->code, EXE_PORTAL_IAT_MARK_NTTERMINATEPROCESS) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, EXE_PORTAL_SLOT_NTTERMINATEPROCESS) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x65) != 0 || mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x04) != 0 || mc_emit_u8(&ctx->code, 0x25) != 0 || mc_emit_u32(&ctx->code, 0x60) != 0) return -1; /* mov rax, gs:[0x60] */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x40) != 0 ||
        mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* mov rax, [rax+0x20] */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x40) != 0 ||
        mc_emit_u8(&ctx->code, 0x28) != 0) return -1; /* mov rax, [rax+0x28] */
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, EXE_PORTAL_SLOT_STDOUT_HANDLE) != 0) return -1; /* mov [r12+0x10], rax */

    if (mc_emit_u8(&ctx->code, 0x65) != 0 || mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x34) != 0 || mc_emit_u8(&ctx->code, 0x25) != 0 || mc_emit_u32(&ctx->code, 0x30) != 0) return -1; /* mov r14, gs:[0x30] */
    if (mc_emit_u8(&ctx->code, 0x4D) != 0 || mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xED) != 0) return -1; /* xor r13, r13 */
    if (mc_emit_u8(&ctx->code, 0x4D) != 0 || mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0) return -1; /* xor r15, r15 */

    if (mc_emit_call_target(ctx, target_name) != 0) return -1;

    if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov edx, eax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0 || mc_emit_u32(&ctx->code, 0xFFFFFFFFU) != 0) return -1; /* mov rcx, -1 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* sub rsp, 0x20 */
    if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, EXE_PORTAL_SLOT_NTTERMINATEPROCESS) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* call rax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* add rsp, 0x20 */
    if (mc_emit_mov_acc_imm(ctx, 0) != 0) return -1;
    return mc_emit_epilogue(ctx);
}

/* ============================================================================
 * Compile-time twin of the runtime float formatter.
 *
 * The emitted formatter (mc_emit_print_double_x86 / _a64) and this function
 * implement the SAME format, so `print(1.5)` (folded at compile time) and
 * `print(x)` (formatted at run time) agree:
 *
 *   0 / -0, nan / -nan, inf / -inf
 *   fixed point with 6 fraction digits (trailing zeros trimmed) for
 *   1e-6 <= |x| < 1e18, scientific otherwise.
 *
 * The rounding step is round-to-nearest-even, matching CVTSD2SI / FCVTNS under
 * the default rounding mode.  No libm is used (the compiler does not link it).
 * ========================================================================== */
static void mc_format_double_c(char *out, size_t out_sz, double v) {
    char buf[80];
    char *p = buf;
    uint64_t bits = 0;
    uint32_t exp_field, mantissa_nonzero;
    int negative;
    double ax;
    if (!out || out_sz == 0) return;
    memcpy(&bits, &v, sizeof(bits));
    negative = (int)(bits >> 63);
    exp_field = (uint32_t)((bits >> 52) & 0x7FF);
    mantissa_nonzero = (bits & 0x000FFFFFFFFFFFFFULL) != 0;
    if (exp_field == 0x7FF) {
        snprintf(out, out_sz, "%s", negative ? (mantissa_nonzero ? "-nan" : "-inf")
                                             : (mantissa_nonzero ? "nan" : "inf"));
        return;
    }
    ax = v < 0.0 ? -v : v;
    if (ax == 0.0) {
        snprintf(out, out_sz, "%s", negative ? "-0" : "0");
        return;
    }
    if (negative) *p++ = '-';
    {
        int scientific = (ax < 1e-6 || ax >= 1e18);
        int exponent = 0;
        if (scientific) {
            while (ax >= 10.0) { ax /= 10.0; exponent++; }
            while (ax < 1.0) { ax *= 10.0; exponent--; }
        }
        {
            unsigned long long ip = (unsigned long long)ax;
            double rem = ax - (double)ip;
            double scaled = rem * 1e6;
            unsigned long long frac = (unsigned long long)scaled;
            double frac2 = scaled - (double)frac;
            char digits[32];
            int nd = 0, i, len;
            if (frac2 > 0.5 || (frac2 == 0.5 && (frac & 1))) frac++;
            if (frac >= 1000000ULL) { ip++; frac -= 1000000ULL; }
            if (ip == 0) digits[nd++] = '0';
            while (ip) { digits[nd++] = (char)('0' + (ip % 10)); ip /= 10; }
            while (nd) *p++ = digits[--nd];
            {
                char fd[6];
                unsigned long long f = frac;
                for (i = 5; i >= 0; i--) { fd[i] = (char)('0' + (f % 10)); f /= 10; }
                len = 6;
                while (len > 0 && fd[len - 1] == '0') len--;
                if (len > 0) {
                    *p++ = '.';
                    for (i = 0; i < len; i++) *p++ = fd[i];
                }
            }
        }
        if (scientific) {
            char ed[8];
            int nd = 0, i;
            unsigned e = (unsigned)(exponent < 0 ? -exponent : exponent);
            *p++ = 'e';
            *p++ = exponent < 0 ? '-' : '+';
            do { ed[nd++] = (char)('0' + (e % 10)); e /= 10; } while (e);
            while (nd < 2) ed[nd++] = '0';
            for (i = nd - 1; i >= 0; i--) *p++ = ed[i];
        }
    }
    *p = '\0';
    snprintf(out, out_sz, "%s", buf);
}

static int mc_emit_print_arg(McCtx *ctx, McPrintMode mode, ASTNode *arg) {
    char tmp[128];
    if (!ctx || !arg) return -1;
    if (mc_ast_literal_is_string(arg)) {
        return mc_emit_print_text(ctx, mode, arg->data.literal.value.str_value);
    }
    /* Compile-time string concatenation: "a" + "b" folds into one literal. */
    if (arg->type == AST_BINARY_OP && strcmp(arg->data.binary_op.op, "+") == 0 &&
        mc_ast_literal_is_string(arg->data.binary_op.left) &&
        mc_ast_literal_is_string(arg->data.binary_op.right)) {
        char joined[1024];
        snprintf(joined, sizeof(joined), "%s%s",
                 arg->data.binary_op.left->data.literal.value.str_value,
                 arg->data.binary_op.right->data.literal.value.str_value);
        return mc_emit_print_text(ctx, mode, joined);
    }
    if (arg->type == AST_LITERAL && arg->data.literal.is_float) {
        mc_format_double_c(tmp, sizeof(tmp), arg->data.literal.value.float_value);
        return mc_emit_print_text(ctx, mode, tmp);
    }
    if (arg->type == AST_LITERAL && !arg->data.literal.is_string) {
        snprintf(tmp, sizeof(tmp), "%lld", (long long)arg->data.literal.value.int_value);
        return mc_emit_print_text(ctx, mode, tmp);
    }
    return mc_emit_print_expr_runtime(ctx, mode, arg);
}

static int mc_emit_modejump32_auto(McCtx *ctx, uint32_t entry, uint32_t load_base) {
    size_t seq_start;
    size_t lgdt_disp_off;
    size_t far_ptr_off;
    size_t gdtr_base_off;
    size_t pm32_off;
    size_t gdtr_off;
    size_t gdt_off;

    if (!ctx || ctx->machine_bits != 16) return -1;
    seq_start = ctx->code.size;

    if (mc_emit_u8(&ctx->code, 0xFA) != 0) return -1; /* cli */

    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0x16) != 0) return -1;
    lgdt_disp_off = ctx->code.size;
    if (mc_emit_u16(&ctx->code, 0) != 0) return -1; /* lgdt [disp16] */

    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov eax, cr0 */
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0) return -1; /* or eax, 1 */
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x22) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov cr0, eax */

    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xEA) != 0) return -1; /* jmp ptr16:32 */
    far_ptr_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1; /* pm32 entry linear */
    if (mc_emit_u16(&ctx->code, 0x0008) != 0) return -1; /* CS selector */

    pm32_off = ctx->code.size - seq_start;
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0 || mc_emit_u16(&ctx->code, 0x0010) != 0) return -1; /* mov ax,0x10 */
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xD8) != 0) return -1; /* mov ds,ax */
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov es,ax */
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xE0) != 0) return -1; /* mov fs,ax */
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xE8) != 0) return -1; /* mov gs,ax */
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* mov ss,ax */
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xBC) != 0 || mc_emit_u32(&ctx->code, 0x0009FC00u) != 0) return -1; /* mov esp,0x9FC00 */
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0 || mc_emit_u32(&ctx->code, entry) != 0) return -1; /* mov eax,entry */
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xE0) != 0) return -1; /* jmp eax */

    gdtr_off = ctx->code.size - seq_start;
    if (mc_emit_u16(&ctx->code, (uint16_t)(3u * 8u - 1u)) != 0) return -1;
    gdtr_base_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;

    gdt_off = ctx->code.size - seq_start;
    if (mc_emit_u64(&ctx->code, 0x0000000000000000ull) != 0) return -1;
    if (mc_emit_u64(&ctx->code, 0x00CF9A000000FFFFull) != 0) return -1;
    if (mc_emit_u64(&ctx->code, 0x00CF92000000FFFFull) != 0) return -1;

    if (mc_patch_u16(&ctx->code, lgdt_disp_off, (uint16_t)(load_base + (uint32_t)gdtr_off)) != 0) return -1;
    if (mc_patch_u32(&ctx->code, far_ptr_off, load_base + (uint32_t)pm32_off) != 0) return -1;
    if (mc_patch_u32(&ctx->code, gdtr_base_off, load_base + (uint32_t)gdt_off) != 0) return -1;
    return 0;
}

static int mc_emit_modejump64_auto(McCtx *ctx, uint64_t entry, uint32_t load_base) {
    size_t seq_start;
    size_t lgdt_disp_off;
    size_t mov_cr3_imm_off;
    size_t far_ptr_off;
    size_t gdtr_base_off;
    size_t lm_off;
    size_t gdtr_off;
    size_t gdt_off;
    size_t pml4_off;
    size_t pdpt_off;
    size_t pd_off;
    uint32_t linear;
    uint32_t pad;
    int i;

    if (!ctx || ctx->machine_bits != 32) return -1;
    seq_start = ctx->code.size;

    if (mc_emit_u8(&ctx->code, 0xFA) != 0) return -1; /* cli */

    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0x15) != 0) return -1;
    lgdt_disp_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1; /* lgdt [disp32] */

    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0 || mc_emit_u8(&ctx->code, 0xE0) != 0) return -1; /* mov eax,cr4 */
    if (mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1; /* or eax,0x20 */
    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x22) != 0 || mc_emit_u8(&ctx->code, 0xE0) != 0) return -1; /* mov cr4,eax */

    if (mc_emit_u8(&ctx->code, 0xB9) != 0 || mc_emit_u32(&ctx->code, 0xC0000080u) != 0) return -1; /* ecx=EFER */
    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x32) != 0) return -1; /* rdmsr */
    if (mc_emit_u8(&ctx->code, 0x0D) != 0 || mc_emit_u32(&ctx->code, 0x00000100u) != 0) return -1; /* or eax,LME */
    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x30) != 0) return -1; /* wrmsr */

    if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1;
    mov_cr3_imm_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1; /* pml4 base */
    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x22) != 0 || mc_emit_u8(&ctx->code, 0xD8) != 0) return -1; /* mov cr3,eax */

    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov eax,cr0 */
    if (mc_emit_u8(&ctx->code, 0x0D) != 0 || mc_emit_u32(&ctx->code, 0x80000001u) != 0) return -1; /* or eax,PG|PE */
    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x22) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov cr0,eax */

    if (mc_emit_u8(&ctx->code, 0xEA) != 0) return -1; /* jmp ptr16:32 */
    far_ptr_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1; /* lm64 entry linear */
    if (mc_emit_u16(&ctx->code, 0x0008) != 0) return -1;

    lm_off = ctx->code.size - seq_start;
    if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0 || mc_emit_u16(&ctx->code, 0x0010) != 0) return -1; /* mov ax,0x10 */
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xD8) != 0) return -1; /* mov ds,ax */
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov es,ax */
    if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* mov ss,ax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0 || mc_emit_u64(&ctx->code, entry) != 0) return -1; /* mov rax,entry */
    if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xE0) != 0) return -1; /* jmp rax */

    gdtr_off = ctx->code.size - seq_start;
    if (mc_emit_u16(&ctx->code, (uint16_t)(3u * 8u - 1u)) != 0) return -1;
    gdtr_base_off = ctx->code.size;
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;

    gdt_off = ctx->code.size - seq_start;
    if (mc_emit_u64(&ctx->code, 0x0000000000000000ull) != 0) return -1;
    if (mc_emit_u64(&ctx->code, 0x00AF9A000000FFFFull) != 0) return -1; /* long-mode code */
    if (mc_emit_u64(&ctx->code, 0x00CF92000000FFFFull) != 0) return -1; /* data */

    linear = load_base + (uint32_t)(ctx->code.size - seq_start);
    pad = (uint32_t)((4096u - (linear & 0xFFFu)) & 0xFFFu);
    for (i = 0; i < (int)pad; i++) {
        if (mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
    }

    pml4_off = ctx->code.size - seq_start;
    if (mc_emit_u64(&ctx->code, 0) != 0) return -1;
    for (i = 0; i < 511; i++) {
        if (mc_emit_u64(&ctx->code, 0) != 0) return -1;
    }

    pdpt_off = ctx->code.size - seq_start;
    if (mc_emit_u64(&ctx->code, 0) != 0) return -1;
    for (i = 0; i < 511; i++) {
        if (mc_emit_u64(&ctx->code, 0) != 0) return -1;
    }

    pd_off = ctx->code.size - seq_start;
    for (i = 0; i < 512; i++) {
        uint64_t pde = 0;
        if (i < 32) {
            pde = ((uint64_t)i * 0x200000ull) | 0x83ull; /* map first 64 MiB, 2MiB pages */
        }
        if (mc_emit_u64(&ctx->code, pde) != 0) return -1;
    }

    if (mc_patch_u32(&ctx->code, lgdt_disp_off, load_base + (uint32_t)gdtr_off) != 0) return -1;
    if (mc_patch_u32(&ctx->code, far_ptr_off, load_base + (uint32_t)lm_off) != 0) return -1;
    if (mc_patch_u32(&ctx->code, gdtr_base_off, load_base + (uint32_t)gdt_off) != 0) return -1;
    if (mc_patch_u32(&ctx->code, mov_cr3_imm_off, load_base + (uint32_t)pml4_off) != 0) return -1;
    if (mc_patch_u64(&ctx->code, pml4_off, ((uint64_t)load_base + (uint64_t)pdpt_off) | 0x3ull) != 0) return -1;
    if (mc_patch_u64(&ctx->code, pdpt_off, ((uint64_t)load_base + (uint64_t)pd_off) | 0x3ull) != 0) return -1;
    return 0;
}

static int mc_emit_hw_isa_param_call(McCtx *ctx,
                                     const char *op,
                                     ASTNode **operands,
                                     int operand_count) {
    uint64_t imm = 0;
    uint64_t imm2 = 0;
    if (!ctx || !op) return -1;

    if (strcmp(op, "sysretrestore") == 0) {
        static const unsigned char seq[] = {
            0x65,0x4C,0x8B,0x14,0x25,0x00,0x00,0x00,0x00, /* mov r10, gs:[0] */
            0x49,0x8B,0x8A,0x3C,0x00,0x00,0x00,
            0x4D,0x8B,0x9A,0x44,0x00,0x00,0x00,
            0x49,0x8B,0x82,0x84,0x00,0x00,0x00,
            0x49,0x8B,0xAA,0x94,0x00,0x00,0x00,
            0x49,0x8B,0xA2,0x18,0x00,0x00,0x00,
            0x0F,0x01,0xF8,
            0x48,0x0F,0x07
        };
        size_t i;
        for (i = 0; i < sizeof(seq); i++) {
            if (mc_emit_u8(&ctx->code, seq[i]) != 0) return -1;
        }
        return 0;
    }

    /* =================================================================
     * LOCK CMPXCHG [rdx], rbx: F0 48 0F B1 1A
     * 工业级 3-Operand / 2-Operand 动态自适应原子比较交换：
     *
     * x86-64 硬件指令规范要求：
     *   RAX = compare_val (期望的内存旧值，Implied Accumulator)
     *   RDX = target_addr (目标物理内存指针，Memory Base)
     *   RBX = swap_val    (要写入的新值，Source Register)
     *
     * 机器码解析：
     *   F0       -> LOCK 前缀
     *   48       -> REX.W (64-bit 宽度)
     *   0F B1    -> CMPXCHG r/m64, r64 操作码
     *   1A       -> ModR/M 字节 (00_011_010):
     *               Mod=00 (内存寻址 [rdx])
     *               Reg=011 (RBX 作为源寄存器，不再与 RAX 冲突!)
     *               R/M=010 (RDX 作为目标内存指针)
     * ================================================================= */
    if (strcmp(op, "lockcmpxchg") == 0) {
        if (!operands || operand_count < 2 || !operands[0] || !operands[1]) return -1;

        if (operand_count >= 3 && operands[2]) {
            /* 3-Operand 模式: lockcmpxchg(target_addr, compare_val, swap_val) */

            /* 1. 计算 swap_val (operands[2]) 到 RAX -> 存入 RBX */
            if (mc_emit_expr(ctx, operands[2]) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x48) != 0 ||
                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC3) != 0) return -1; /* mov rbx, rax */

            /* 2. 计算 compare_val (operands[1]) 到 RAX -> 暂存至 R8 */
            if (mc_emit_expr(ctx, operands[1]) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x49) != 0 ||
                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov r8, rax */

            /* 3. 计算 target_addr (operands[0]) 到 RAX -> 存入 RDX */
            if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x48) != 0 ||
                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov rdx, rax */

            /* 4. 从 R8 恢复 compare_val 到 RAX */
            if (mc_emit_u8(&ctx->code, 0x4C) != 0 ||
                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov rax, r8 */
        } else {
            /* 2-Operand 模式: lockcmpxchg(target_addr, swap_val) */
            /* 此时 RAX 中已存有上个语句 (var rax = compare/val) 绑定的旧值，必须完整保护！ */

            /* 1. 将现有的 RAX (compare_val) 压入 R8 暂存，防止被后续表达式计算污染 */
            if (mc_emit_u8(&ctx->code, 0x49) != 0 ||
                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov r8, rax */

            /* 2. 计算 swap_val (operands[1]) 到 RAX -> 存入专用的源寄存器 RBX */
            if (mc_emit_expr(ctx, operands[1]) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x48) != 0 ||
                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC3) != 0) return -1; /* mov rbx, rax */

            /* 3. 计算 target_addr (operands[0]) 到 RAX -> 存入 RDX */
            if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x48) != 0 ||
                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov rdx, rax */

            /* 4. 从 R8 无损还原真正的 compare_val 到 RAX */
            if (mc_emit_u8(&ctx->code, 0x4C) != 0 ||
                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* mov rax, r8 */
        }

        /* 5. 发射真正的 x86-64 硬件指令: lock cmpxchg (%rdx), %rbx */
        if (mc_emit_u8(&ctx->code, 0xF0) != 0) return -1; /* LOCK 前缀 */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xB1) != 0) return -1; /* CMPXCHG 操作码 */
        if (mc_emit_u8(&ctx->code, 0x1A) != 0) return -1; /* ModR/M: [rdx], rbx */
        return 0;
    }

    /* LOCK XADD [rdx], rax: F0 48 0F C1 02
     * 原子交换加：RAX = [RDX]，然后 [RDX] = 原[RAX] + RAX。
     * 用于原子计数器递增（如 PDN 引用计数、超块分配计数）。 */
    if (strcmp(op, "lockxadd") == 0) {
        if (operand_count != 2 || !operands || !operands[0] || !operands[1]) return -1;
        /* 计算增量值到 RAX */
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1;
        /* R8 = RAX（保护增量值） */
        if (mc_emit_u8(&ctx->code, 0x49) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        /* 计算内存地址到 RDX */
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov rdx, rax */
        /* RAX = R8（恢复增量值） */
        if (mc_emit_u8(&ctx->code, 0x4C) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        /* LOCK XADD [rdx], rax */
        if (mc_emit_u8(&ctx->code, 0xF0) != 0) return -1; /* LOCK prefix */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; /* XADD */
        if (mc_emit_u8(&ctx->code, 0x02) != 0) return -1; /* ModRM: [rdx], rax */
        return 0;
    }

    /* LOCK BTS [rdx], rax: F0 48 0F AB 02
     * 原子测试并置位：将 [RDX] 中由 RAX 指定的位复制到 CF，然后置该位为1。
     * 用于 SRBM 超块位图的多核安全置位（无锁帧分配）。 */
    if (strcmp(op, "lockbts") == 0) {
        if (operand_count != 2 || !operands || !operands[0] || !operands[1]) return -1;
        /* 计算位偏移到 RAX */
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1;
        /* R8 = RAX（保护位偏移） */
        if (mc_emit_u8(&ctx->code, 0x49) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        /* 计算内存地址到 RDX */
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov rdx, rax */
        /* RAX = R8（恢复位偏移） */
        if (mc_emit_u8(&ctx->code, 0x4C) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        /* LOCK BTS [rdx], rax */
        if (mc_emit_u8(&ctx->code, 0xF0) != 0) return -1; /* LOCK prefix */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xAB) != 0) return -1; /* BTS */
        if (mc_emit_u8(&ctx->code, 0x02) != 0) return -1; /* ModRM: [rdx], rax */
        return 0;
    }

    /* LOCK BTR [rdx], rax: F0 48 0F B3 02
     * 原子测试并清位：将 [RDX] 中由 RAX 指定的位复制到 CF，然后清该位为0。
     * 用于 SRBM 超块位图的多核安全清位（无锁帧释放）。 */
    if (strcmp(op, "lockbtr") == 0) {
        if (operand_count != 2 || !operands || !operands[0] || !operands[1]) return -1;
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x49) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC2) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x4C) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xF0) != 0) return -1; /* LOCK prefix */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xB3) != 0) return -1; /* BTR */
        if (mc_emit_u8(&ctx->code, 0x02) != 0) return -1; /* ModRM: [rdx], rax */
        return 0;
    }

    /* LOCK XCHG [rdx], rax: F0 48 87 02
     * 原子交换：RAX 与 [RDX] 内容互换。
     * 用于无锁队列的头尾指针原子更新。 */
    if (strcmp(op, "lockxchg") == 0) {
        if (operand_count != 2 || !operands || !operands[0] || !operands[1]) return -1;
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x49) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC2) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x4C) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xF0) != 0) return -1; /* LOCK prefix */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W */
        if (mc_emit_u8(&ctx->code, 0x87) != 0) return -1; /* XCHG */
        if (mc_emit_u8(&ctx->code, 0x02) != 0) return -1; /* ModRM: [rdx], rax */
        return 0;
    }
    
    /* =================================================================
     * INVLPG [rax]: 0F 01 38
     * 工业级单页 TLB 刷新：计算目标虚拟地址到 RAX 后，发射 invlpg [rax] 机器码
     * ================================================================= */
    if (strcmp(op, "invlpg") == 0) {
        if (operand_count != 1 || !operands || !operands[0]) return -1;
        /* 1. 计算目标虚拟地址表达式并加载到 RAX */
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        /* 2. 依次发射操作码 0F 01 和 ModRM 38 */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x01) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0x38);
    }

    /* =================================================================
     * XSAVE64/XRSTOR64/FXSAVE64/FXRSTOR64 [rax]: REX.W 0F AE /4 /5 /0 /1
     * 工业级 FPU/AVX 扩展状态物理落盘与还原：
     *   xsave64  = 48 0F AE 20  (ModRM: mod=00, reg=/4, rm=000 [rax])
     *   xrstor64 = 48 0F AE 28  (ModRM: mod=00, reg=/5, rm=000 [rax])
     *   fxsave64 = 48 0F AE 00  (ModRM: mod=00, reg=/0, rm=000 [rax])
     *   fxrstor64= 48 0F AE 08  (ModRM: mod=00, reg=/1, rm=000 [rax])
     * 调用约定：目标线性地址先由 mc_emit_expr 计算装载至 RAX，
     * EDX:EAX 由调用方预先装载请求功能掩码（xsave 系列）
     * ================================================================= */
    /* XSAVE64/XRSTOR64 [RBX]：调用方把目标地址表达式交给本内联序列。
     * 与上面的 [RAX] 版本不同，这里在计算完指针后把它搬到 RBX，再把
     * EDX:EAX 装成全功能掩码，最后发射 [RBX]。XSAVE 的掩码占用 EDX:EAX，
     * 因此指针不能留在 RAX —— 这是 AVX/AVX-512 上下文落盘的硬约束。 */
    if (strcmp(op, "xsave64/any") == 0 || strcmp(op, "xrstor64/any") == 0 ||
        strcmp(op, "xsave64/all") == 0 || strcmp(op, "xrstor64/all") == 0) {
        if (operand_count != 1 || !operands || !operands[0]) return -1;
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        /* mov rbx, rax */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC3) != 0) return -1;
        /* EDX:EAX = XCR0 子集：/any 只覆盖 x87/SSE/AVX (0x7)；
         * /all 覆盖 AVX-512 位 (0xE7)。绝不能使用 ~0（保留位 #GP）。 */
        if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1;
        uint32_t mask = (strstr(op, "/all") != NULL) ? 0xE7u : 0x7u;
        if (mc_emit_u32(&ctx->code, mask) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
        if (mc_emit_u32(&ctx->code, 0u) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xAE) != 0) return -1;
        if (strcmp(op, "xsave64/any") == 0 || strcmp(op, "xsave64/all") == 0) {
            return mc_emit_u8(&ctx->code, 0x23); /* /4, rm=011 [rbx] */
        }
        return mc_emit_u8(&ctx->code, 0x2B);     /* /5, rm=011 [rbx] */
    }

    if (strcmp(op, "xsave64") == 0 || strcmp(op, "xsave") == 0 ||
        strcmp(op, "xrstor64") == 0 || strcmp(op, "xrstor") == 0 ||
        strcmp(op, "fxsave64") == 0 || strcmp(op, "fxsave") == 0 ||
        strcmp(op, "fxrstor64") == 0 || strcmp(op, "fxrstor") == 0) {
        if (operand_count != 1 || !operands || !operands[0]) return -1;
        /* 1. 计算目标内存线性地址表达式并加载到 RAX */
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        /* 2. 发射 REX.W 前缀与 0F AE 操作码 */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xAE) != 0) return -1;
        /* 3. 按 /digit 选择 ModRM reg 字段 */
        if (strcmp(op, "xsave64") == 0 || strcmp(op, "xsave") == 0) {
            return mc_emit_u8(&ctx->code, 0x20);
        }
        if (strcmp(op, "xrstor64") == 0 || strcmp(op, "xrstor") == 0) {
            return mc_emit_u8(&ctx->code, 0x28);
        }
        if (strcmp(op, "fxsave64") == 0 || strcmp(op, "fxsave") == 0) {
            return mc_emit_u8(&ctx->code, 0x00);
        }
        return mc_emit_u8(&ctx->code, 0x08); /* fxrstor64 / fxrstor */
    }

    /* =================================================================
    * WRPKRU: 0F 01 EF
    * 工业级域保护键写入：直接发射 wrpkru 机器码（值已提前在 EAX/ECX/EDX 中装载）
    * ================================================================= */
    if (strcmp(op, "wrpkru") == 0) {
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x01) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0xEF);
    }

    if (strcmp(op, "intcall") == 0) {
        if (operand_count != 1 || !operands || !operands[0]) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm > 0xFFu) return -1;
        if (mc_emit_u8(&ctx->code, 0xCD) != 0) return -1; /* int imm8 */
        return mc_emit_u8(&ctx->code, (uint8_t)imm);
    }

    if (strcmp(op, "inport") == 0) {
        if (operand_count != 1 || !operands || !operands[0]) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm > 0xFFFFu) return -1;
        if (imm <= 0xFFu) {
            if (mc_emit_u8(&ctx->code, 0xE4) != 0) return -1; /* in al, imm8 */
            if (mc_emit_u8(&ctx->code, (uint8_t)imm) != 0) return -1;
        } else {
            /* SD-4: `66 BA imm16` = mov dx, imm16.  WITHOUT the 0x66 this is a
             * 4-byte `mov edx, imm32` that swallows the following EC as immediate
             * bytes, so the `in` never executes.  Measured before the fix:
             * `BA FD 03 EC 0F` disassembles to `mov edx,0xfec03fd`. */
            if (mc_emit_mov_dx_imm_prefixed(ctx, (uint16_t)imm) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1; /* in al, dx */
        }
        /* movzx eax, al -> 0F B6 C0 */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xB6) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0xC0);
    }

    if (strcmp(op, "outport") == 0) {
        if (operand_count != 2 || !operands || !operands[0] || !operands[1]) return -1;
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1; /* value -> acc (AL low8) */
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm > 0xFFFFu) return -1;
        if (imm <= 0xFFu) {
            if (mc_emit_u8(&ctx->code, 0xE6) != 0) return -1; /* out imm8, al */
            return mc_emit_u8(&ctx->code, (uint8_t)imm);
        }
        /* SD-4: same 0x66 requirement as `inport`; measured before the fix:
         * `BA F8 03 EE 48` disassembles to `mov edx,0x48ee03f8`, so `out` never
         * executed and the whole aefs/diag/* channel was a silent no-op. */
        if (mc_emit_mov_dx_imm_prefixed(ctx, (uint16_t)imm) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0xEE);              /* out dx, al */
    }

    if (strcmp(op, "inport16") == 0) {
        if (operand_count != 1 || !operands || !operands[0]) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm > 0xFFFFu) return -1;
        if (imm <= 0xFFu) {
            if (ctx->machine_bits != 16) {
                if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* AX width */
            }
            if (mc_emit_u8(&ctx->code, 0xE5) != 0) return -1; /* in ax, imm8 */
            if (mc_emit_u8(&ctx->code, (uint8_t)imm) != 0) return -1;
        } else {
            /* SD-4: the 0x66 belongs to `mov dx, imm16` and then AGAIN to the
             * `in`, not once at the top of the sequence. */
            if (mc_emit_mov_dx_imm_prefixed(ctx, (uint16_t)imm) != 0) return -1;
            if (ctx->machine_bits != 16) {
                if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* AX width for the IN */
            }
            if (mc_emit_u8(&ctx->code, 0xED) != 0) return -1; /* in ax, dx */
        }
        if (ctx->machine_bits == 16) {
            if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB7) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* movzx ax,ax */
        } else {
            if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB7) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* movzx eax,ax */
        }
        return 0;
    }

    if (strcmp(op, "outport16") == 0) {
        if (operand_count != 2 || !operands || !operands[0] || !operands[1]) return -1;
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1; /* value in acc -> AX low16 */
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm > 0xFFFFu) return -1;
        if (imm <= 0xFFu) {
            if (ctx->machine_bits != 16) {
                if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* AX width */
            }
            if (mc_emit_u8(&ctx->code, 0xE7) != 0) return -1; /* out imm8, ax */
            return mc_emit_u8(&ctx->code, (uint8_t)imm);
        }
        /* SD-4: 0x66 for `mov dx, imm16`, then 0x66 again for the `out`. */
        if (mc_emit_mov_dx_imm_prefixed(ctx, (uint16_t)imm) != 0) return -1;
        if (ctx->machine_bits != 16) {
            if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* AX width for the OUT */
        }
        return mc_emit_u8(&ctx->code, 0xEF);              /* out dx, ax */
    }

    if (strcmp(op, "inport32") == 0) {
        if (operand_count != 1 || !operands || !operands[0]) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm > 0xFFFFu) return -1;
        if (ctx->machine_bits == 16) {
            if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* EAX width in 16-bit mode */
        }
        if (imm <= 0xFFu) {
            if (mc_emit_u8(&ctx->code, 0xE5) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)imm);
        }
        if (ctx->machine_bits == 16) {
            if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
            if (mc_emit_u16(&ctx->code, (uint16_t)imm) != 0) return -1;
        } else {
            if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
            if (mc_emit_u32(&ctx->code, (uint32_t)(imm & 0xFFFFu)) != 0) return -1;
        }
        return mc_emit_u8(&ctx->code, 0xED);
    }

    if (strcmp(op, "outport32") == 0) {
        if (operand_count != 2 || !operands || !operands[0] || !operands[1]) return -1;
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm > 0xFFFFu) return -1;
        if (ctx->machine_bits == 16) {
            if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* EAX width */
        }
        if (imm <= 0xFFu) {
            if (mc_emit_u8(&ctx->code, 0xE7) != 0) return -1;
            return mc_emit_u8(&ctx->code, (uint8_t)imm);
        }
        if (ctx->machine_bits == 16) {
            if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
            if (mc_emit_u16(&ctx->code, (uint16_t)imm) != 0) return -1;
        } else {
            if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
            if (mc_emit_u32(&ctx->code, (uint32_t)(imm & 0xFFFFu)) != 0) return -1;
        }
        return mc_emit_u8(&ctx->code, 0xEF);
    }

    if (strcmp(op, "modejump32") == 0) {
        if (operand_count != 1 && operand_count != 2) return -1;
        if (!operands || !operands[0]) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (operand_count == 2) {
            if (!operands[1]) return -1;
            if (mc_eval_const_expr(ctx, operands[1], &imm2) != 0) return -1;
        } else {
            imm2 = 0x7C00u;
        }
        if (imm > 0xFFFFFFFFull || imm2 > 0xFFFFFFFFull) return -1;
        return mc_emit_modejump32_auto(ctx, (uint32_t)imm, (uint32_t)imm2);
    }

    if (strcmp(op, "modejump64") == 0) {
        if (operand_count != 1 && operand_count != 2) return -1;
        if (!operands || !operands[0]) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (operand_count == 2) {
            if (!operands[1]) return -1;
            if (mc_eval_const_expr(ctx, operands[1], &imm2) != 0) return -1;
        } else {
            imm2 = 0x8000u;
        }
        if (imm2 > 0xFFFFFFFFull) return -1;
        return mc_emit_modejump64_auto(ctx, imm, (uint32_t)imm2);
    }

    /* =================================================================
     * T2.5（HANDOVER §4.5，Q3 裁定 (a)）：带操作数的特权指令
     *
     * 统一约定（与 invlpg/lgdt 一致）：先 mc_emit_expr 把操作数装入 RAX，
     * 再发射固定 ModRM。调用方负责保证值已就绪。
     * ================================================================= */

    /* LTR AX: 0F 00 D8（ModRM mod=11, reg=011(/3), rm=000）。
     * 装载任务寄存器 TR —— T2.1 的 GDT/TSS 就位后必须执行，否则 Ring 3 中断
     * 没有合法的特权栈可切。操作数 = 段选择子（如 TSS 描述符 0x30）。 */
    /* WRMSR(msr, value): 带操作数的形式（R-37）。
     *
     * 为什么必须有这一形式：`reg<"X"> = expr` 一律经 RAX 中转
     * （`mov rax,expr; mov X,rax`），且表达式求值会借用 RCX
     * （`value >> 32` 生成 `mov rax,0x20; pop rcx; xchg; shr rax,cl`，把 RCX 留成 0x20）。
     * 因此调用方**无法**用 reg<> 把 RCX 与 EDX:EAX 同时装对：
     * 最后一条赋值必然覆盖 RAX，先装的 RCX 又会被移位计数踩掉。
     * 实测症状：先装 RCX 会写到 MSR 0x20（不报错、目标 MSR 不动），
     * 后装 RCX 则 EAX 变成 MSR 地址并写坏 EFER。
     *
     * 这里由编译器直接装寄存器，顺序固定且全部用**立即数移位**（`shr rdx, 0x20`，C1 /5 ib），
     * 不再借用 CL，于是 RCX 装好之后不会被任何人碰：
     *     value -> RAX ; push
     *     msr   -> RAX ; mov rcx, rax
     *     pop rax                       (EAX = 低 32 位)
     *     mov rdx, rax ; shr rdx, 0x20  (EDX = 高 32 位)
     *     0F 30                         (wrmsr)
     */
    if (strcmp(op, "wrmsr") == 0 && operand_count == 2) {
        if (!operands || !operands[0] || !operands[1]) return -1;
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1;      /* value -> RAX */
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;        /* push rax */
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;      /* msr -> RAX */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;        /* mov rcx, rax */
        if (mc_emit_u8(&ctx->code, 0x58) != 0) return -1;        /* pop rax */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC2) != 0) return -1;        /* mov rdx, rax */
        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xEA) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x20) != 0) return -1;        /* shr rdx, 0x20 */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0x30);                     /* wrmsr */
    }

    if (strcmp(op, "ltr") == 0) {
        if (operand_count != 1 || !operands || !operands[0]) return -1;
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0xD8);
    }

    /* MOVCR: 0F 20 /r (读) 与 0F 22 /r (写)。
     *
     * 既有语法 `CPU/Current\Control\CRn` 已能读写控制寄存器，但那**不覆盖**
     * 任意寄存器与软件选择 CR 的组合。本操作名给出一个显式、可测的形式：
     *   movcr(cr)         -> MOV RAX, CRn   （结果在 RAX）
     *   movcr(cr, value)  -> MOV CRn, RAX   （value 先装入 RAX）
     * cr 必须是编译期常量 0/2/3/4/8；其余值明确拒绝（而不是静默写错寄存器）。
     * ModRM: mod=11, reg=CRn, rm=000(RAX) -> 0xC0 | (cr << 3)。 */
    if (strcmp(op, "movcr") == 0) {
        if (operand_count != 1 && operand_count != 2) return -1;
        if (!operands || !operands[0]) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm != 0 && imm != 2 && imm != 3 && imm != 4 && imm != 8) {
            mc_error(ctx, NULL,
                     "movcr: unsupported control register CR%llu "
                     "(only CR0/CR2/CR3/CR4/CR8 exist)",
                     (unsigned long long)imm);
            return -1;
        }
        if (operand_count == 2) {
            if (!operands[1]) return -1;
            if (mc_emit_expr(ctx, operands[1]) != 0) return -1;   /* value -> RAX */
            if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x22) != 0) return -1;     /* MOV CRn, r64 */
        } else {
            if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x20) != 0) return -1;     /* MOV r64, CRn */
        }
        return mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | ((uint8_t)imm << 3)));
    }

    /* INVPCID [RAX], type: 66 0F 38 82 /r。
     * 按 PCID/全局/单地址/全地址四种类型失效 TLB（M4/M8 的 APGP 剪除需要）。
     *   invpcid(type, desc_ptr) —— desc_ptr 装入 RAX，type 必须是常量 0..3，
     *   因为它编码在 ModRM 的 reg 字段里。 */
    if (strcmp(op, "invpcid") == 0) {
        if (operand_count != 2 || !operands || !operands[0] || !operands[1]) return -1;
        if (mc_eval_const_expr(ctx, operands[0], &imm) != 0) return -1;
        if (imm > 3) {
            mc_error(ctx, NULL,
                     "invpcid: invalid type %llu (valid: 0=individual-address, "
                     "1=single-context, 2=all-context, 3=all-context-including-globals)",
                     (unsigned long long)imm);
            return -1;
        }
        if (mc_emit_expr(ctx, operands[1]) != 0) return -1;        /* desc -> RAX */
        if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x38) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x82) != 0) return -1;
        /* ModRM: mod=00 (memory, [RAX]), reg=type, rm=000 */
        return mc_emit_u8(&ctx->code, (uint8_t)(((uint8_t)imm & 0x7) << 3));
    }

    return -1;
}

static int mc_collect_print_args(ASTNode *call, McPrintArgs *out) {
    int i;
    if (!call || !out || call->type != AST_CALL) return -1;
    memset(out, 0, sizeof(*out));
    for (i = 0; i < call->data.call.arg_count; i++) {
        ASTNode *arg = call->data.call.args[i];
        if (arg && arg->type == AST_ASSIGNMENT &&
            arg->data.assignment.left && arg->data.assignment.left->type == AST_IDENT &&
            arg->data.assignment.right) {
            const char *k = arg->data.assignment.left->data.ident.name;
            if (!k) return -1;
            if (strcmp(k, "sep") == 0) {
                if (out->sep_expr) return -1;
                out->sep_expr = arg->data.assignment.right;
                continue;
            }
            if (strcmp(k, "end") == 0) {
                if (out->end_expr) return -1;
                out->end_expr = arg->data.assignment.right;
                continue;
            }
            if (strcmp(k, "file") == 0) {
                if (out->file_expr) return -1;
                out->file_expr = arg->data.assignment.right;
                continue;
            }
            if (strcmp(k, "flush") == 0) {
                if (out->flush_expr) return -1;
                out->flush_expr = arg->data.assignment.right;
                continue;
            }
            return -1;
        }
        if (out->positional_count >= (int)(sizeof(out->positional) / sizeof(out->positional[0]))) return -1;
        out->positional[out->positional_count++] = arg;
    }
    return 0;
}

static int mc_a64_reg_id_from_name(const char *name) {
    int reg_id;
    int bits;
    int is_sp;
    if (!name) return -1;
    if (a64_lookup_gpr(name, &reg_id, &bits, &is_sp) != 0) return -1;
    return reg_id;
}

static int mc_extract_reg_name_from_type(const char *type_name, char *out, size_t out_sz) {
    const char *lt;
    const char *comma;
    size_t len;
    if (!type_name || !out || out_sz == 0) return -1;
    type_name = mc_trim_type_prefixes(type_name);
    if (strncmp(type_name, "reg<", 4) != 0) return -1;
    lt = type_name + 4;
    comma = strchr(lt, ',');
    if (!comma) comma = strchr(lt, '>');
    if (!comma || comma <= lt) return -1;
    len = (size_t)(comma - lt);
    if (len >= out_sz) return -1;
    memcpy(out, lt, len);
    out[len] = '\0';
    if (out[0] == '"' && len >= 2 && out[len - 1] == '"') {
        memmove(out, out + 1, len - 2);
        out[len - 2] = '\0';
    }
    return 0;
}

static int mc_emit_a64_bool_from_cond(McCtx *ctx, int cond) {
    int l_true;
    int l_end;
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    l_true = mc_new_label(ctx);
    l_end = mc_new_label(ctx);
    if (l_true < 0 || l_end < 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, cond, l_true) != 0) return -1;
    if (mc_emit_mov_acc_imm(ctx, 0) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_end) != 0) return -1;
    if (mc_bind_label(ctx, l_true) != 0) return -1;
    if (mc_emit_mov_acc_imm(ctx, 1) != 0) return -1;
    return mc_bind_label(ctx, l_end);
}

static int mc_emit_a64_sysreg_read(const char *reg_name, McCtx *ctx) {
    uint32_t mrs_base;
    if (!ctx || !reg_name) return -1;
    if (a64_lookup_sysreg(reg_name, &mrs_base, NULL) != 0) return -1;
    return mc_emit_a64_insn(&ctx->code, mrs_base);
}

static int mc_emit_a64_sysreg_write(const char *reg_name, McCtx *ctx) {
    uint32_t msr_base;
    if (!ctx || !reg_name) return -1;
    if (a64_lookup_sysreg(reg_name, NULL, &msr_base) != 0 || msr_base == 0) return -1;
    return mc_emit_a64_insn(&ctx->code, msr_base);
}

static int mc_emit_hw_isa_param_call_a64(McCtx *ctx,
                                         const char *op,
                                         ASTNode **operands,
                                         int operand_count) {
    if (!ctx || !op || !mc_is_aarch64(ctx)) return -1;
    if (strcmp(op, "syscall") == 0 || strcmp(op, "svc") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_SVC_0);
    }
    if (strcmp(op, "hvc") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_HVC_0);
    }
    if (strcmp(op, "eret") == 0 || strcmp(op, "sysret") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_ERET);
    }
    if (strcmp(op, "pause") == 0 || strcmp(op, "yield") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_YIELD);
    }
    if (strcmp(op, "wfi") == 0 || strcmp(op, "hlt") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_WFI);
    }
    if (strcmp(op, "wfe") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_WFE);
    }
    if (strcmp(op, "sev") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_SEV);
    }
    if (strcmp(op, "sevl") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_SEVL);
    }
    if (strcmp(op, "mfence") == 0 || strcmp(op, "dsb") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_DSB_SY);
    }
    if (strcmp(op, "sfence") == 0 || strcmp(op, "lfence") == 0 || strcmp(op, "dmb") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_DMB_SY);
    }
    if (strcmp(op, "isb") == 0) {
        return mc_emit_a64_insn(&ctx->code, A64_INSN_ISB);
    }
    if (strcmp(op, "goto") == 0) {
        if (operand_count < 1 || !operands || !operands[0]) return -1;
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, a64_insn_br(0));
    }
    if (strcmp(op, "call") == 0) {
        if (operand_count < 1 || !operands || !operands[0]) return -1;
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, a64_insn_blr(0));
    }
    if (strcmp(op, "clflush") == 0) {
        if (operand_count < 1 || !operands || !operands[0]) return -1;
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, A64_INSN_DC_CVAC_X0);
    }
    if (strcmp(op, "prefetcht0") == 0) {
        if (operand_count < 1 || !operands || !operands[0]) return -1;
        if (mc_emit_expr(ctx, operands[0]) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, A64_INSN_PRFM_PLDL1KEEP_X0);
    }
    return -1;
}

/* Address of an `obj\member` access on AArch64.  The generic
 * mc_emit_address_of_access() emits x86 ModRM/add bytes, so calling it on this
 * target silently corrupted the instruction stream; this is the AArch64 twin
 * (resolved layout -> base address -> immediate offset). */
static int mc_emit_a64_address_of_access(McCtx *ctx, ASTNode *access,
                                         const char **field_type_out,
                                         uint32_t *field_size_out) {
    if (!ctx || !access || access->type != AST_ACCESS) return -1;
    if (access->data.access.member &&
        strcmp(access->data.access.member, "[index]") == 0) {
        uint32_t w = mc_access_index_elem_size(ctx, access);
        if (mc_emit_indexed_address(ctx, access) != 0) return -1;
        if (field_type_out) *field_type_out = mc_access_runtime_type_name(ctx, access);
        if (field_size_out) *field_size_out = w;
        return 0;
    }
    {
        McStructInfo *base_struct = NULL;
        McStructField *field = NULL;
        if (mc_emit_a64_struct_base(ctx, access->data.access.object, &base_struct) == 0 &&
            base_struct && access->data.access.member) {
            field = mc_find_struct_field(base_struct, access->data.access.member);
            if (field) {
                if (field->offset != 0 &&
                    mc_emit_a64_adjust_reg_imm(ctx, 0, 0, (int32_t)field->offset) != 0) return -1;
                if (field_type_out) *field_type_out = field->type_name;
                if (field_size_out) *field_size_out = field->size;
                return 0;
            }
        }
    }
    mc_error(ctx, access,
             "Cannot resolve field address '%s' (the base must be a variable/pointer "
             "whose struct layout is known)",
             access->data.access.member ? access->data.access.member : "?");
    return -1;
}

/* ============================================================================
 * AArch64 type-directed scalar / floating-point operations.
 *
 * Value convention (same as the rest of the backend): a scalar's VALUE lives in
 * X0; a floating value is its raw IEEE-754 bit pattern.  The binary helper below
 * expects the left operand in X1 and the right in X0 and leaves the result in
 * X0, which is exactly what mc_emit_expr_a64's binary path already sets up.
 * ========================================================================== */

/* Access width for a struct field of `size` bytes on AArch64.  A 1- or 2-byte
 * field must be loaded/stored with LDRB/STRB or LDRH/STRH: the old
 * `(size <= 4) ? 4 : 8` widened a UInt8 field access to 4 bytes and silently
 * read/clobbered its neighbours. */
static uint32_t mc_a64_field_access_width(uint32_t size) {
    if (size == 1) return 1;
    if (size == 2) return 2;
    if (size <= 4) return 4;
    return 8;
}

/* Convert the integer/float value in GPR `gpr` into scalar FP register `freg`.
 * Floats are bit-moved; integers are converted with SCVTF (signed) or the
 * halve-and-double trick (unsigned, exact for the whole 64-bit range). */
static int mc_a64_int_to_fp(McCtx *ctx, int gpr, McScalarClass cls, int is_double, int freg) {
    int l_high, l_done;
    if (!ctx || gpr < 0 || gpr > 31 || freg < 0 || freg > 31) return -1;
    if (cls == MC_SC_F64) {
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(freg, gpr)) != 0) return -1;
        if (!is_double) return mc_emit_a64_insn(&ctx->code, a64_insn_fcvt_s_from_d(freg, freg));
        return 0;
    }
    if (cls == MC_SC_F32) {
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_s_from_w(freg, gpr)) != 0) return -1;
        if (is_double) return mc_emit_a64_insn(&ctx->code, a64_insn_fcvt_d_from_s(freg, freg));
        return 0;
    }
    if (cls == MC_SC_SINT) {
        return mc_emit_a64_insn(&ctx->code, a64_insn_scvtf(freg, gpr, is_double, 1));
    }
    /* Unsigned / Bool / Unknown: SCVTF interprets the register as signed, so
     * values with bit 63 set need (x>>1)|(x&1) converted and then doubled. */
    l_high = mc_new_label(ctx);
    l_done = mc_new_label(ctx);
    if (l_high < 0 || l_done < 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(gpr)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 4 /* MI: negative as signed, i.e. >= 2^63 */, l_high) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_scvtf(freg, gpr, is_double, 1)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_high) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_lsr_imm(9, gpr, 1)) != 0) return -1;
    /* X10 = bit 0 of Xgpr.  NOT `and_imm`: that encoder writes the raw value into
     * the imm12 field, but AArch64 logical immediates are a bitmask encoding. */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ubfx_reg(10, gpr, 0, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_orr_reg(9, 9, 10)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_scvtf(freg, 9, is_double, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fadd(freg, freg, freg, is_double)) != 0) return -1;
    return mc_bind_label(ctx, l_done);
}

/* Convert the scalar FP value in `freg` to an integer in X0, honouring the
 * target signedness (unsigned values at or above 2^63 take the offset path). */
static int mc_a64_fp_to_int(McCtx *ctx, int freg, int is_double, McScalarClass cls) {
    int l_high, l_done;
    if (!ctx || freg < 0 || freg > 31) return -1;
    if (cls == MC_SC_SINT) {
        return mc_emit_a64_insn(&ctx->code, a64_insn_fcvtzs(0, freg, is_double, 1));
    }
    if (cls != MC_SC_UINT && cls != MC_SC_BOOL && cls != MC_SC_UNKNOWN) return -1;
    l_high = mc_new_label(ctx);
    l_done = mc_new_label(ctx);
    if (l_high < 0 || l_done < 0) return -1;
    if (is_double) {
        if (mc_emit_a64_load_imm_reg(ctx, 9, 0x43E0000000000000ULL) != 0) return -1; /* 2^63 as double */
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(1, 9)) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp(freg, 1, 1)) != 0) return -1;
    } else {
        if (mc_emit_a64_load_imm_reg(ctx, 9, 0x5F000000ULL) != 0) return -1;         /* 2^63 as float */
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_s_from_w(1, 9)) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp(freg, 1, 0)) != 0) return -1;
    }
    /* FCMP sets N=1 when the value is below 2^63, and that is the common case:
     * it must fall through to the DIRECT FCVTZS below.  Branching on MI here
     * sent every ordinary value (1200, 2400, ...) through the >= 2^63 offset
     * path, where `value - 2^63` is rounded to a 2048-spaced double and the
     * result came out as the leading power of two (1200 -> 1024, 2400 -> 2048).
     * PL (N=0) selects the offset path only for values >= 2^63; NaN also has
     * N=0 and lands on the offset path, which returns INT64_MIN exactly like
     * x86's CVTTSD2SI. */
    if (mc_emit_a64_bcond_label(ctx, 5 /* PL: value >= 2^63 */, l_high) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fcvtzs(0, freg, is_double, 1)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_high) != 0) return -1;
    if (is_double) {
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fsub(2, freg, 1, 1)) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fcvtzs(0, 2, 1, 1)) != 0) return -1;
    } else {
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fsub(2, freg, 1, 0)) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_fcvtzs(0, 2, 0, 1)) != 0) return -1;
    }
    if (mc_emit_a64_load_imm_reg(ctx, 9, 0x8000000000000000ULL) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_reg(0, 0, 9)) != 0) return -1;
    return mc_bind_label(ctx, l_done);
}

/* Sign-extend (sign != 0) or zero-extend the accumulator to the width named by
 * `type_name`.  A no-op for 64-bit and non-integer names. */
static int mc_emit_a64_extend_acc_for_type(McCtx *ctx, const char *type_name, int sign) {
    char buf[128];
    const char *t;
    if (!ctx || !type_name) return 0;
    t = mc_unwrap_type_text(type_name, buf, sizeof(buf));
    if (!t) return 0;
    if (strcmp(t, "Int8") == 0 || strcmp(t, "UInt8") == 0 ||
        strcmp(t, "i8") == 0 || strcmp(t, "u8") == 0 ||
        strcmp(t, "Bool") == 0 || strcmp(t, "bool") == 0)
        return mc_emit_a64_insn(&ctx->code, sign ? a64_insn_sxtb_reg(0, 0) : a64_insn_uxtb_reg(0, 0));
    if (strcmp(t, "Int16") == 0 || strcmp(t, "UInt16") == 0 ||
        strcmp(t, "i16") == 0 || strcmp(t, "u16") == 0)
        return mc_emit_a64_insn(&ctx->code, sign ? a64_insn_sxth_reg(0, 0) : a64_insn_uxth_reg(0, 0));
    if (strcmp(t, "Int32") == 0 || strcmp(t, "i32") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_sxtw_reg(0, 0));
    if (strcmp(t, "UInt32") == 0 || strcmp(t, "u32") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_uxtw_reg(0, 0));
    return 0;
}

/* Convert the accumulator value to the named scalar type (used by `as` casts,
 * compound assignment result coercion and typed stores). */
static int mc_emit_cast_acc_to_type_a64(McCtx *ctx, McScalarClass from, const char *target_type_name) {
    char buf[128];
    const char *t;
    McScalarClass to;
    if (!ctx || !target_type_name) return 0;
    t = mc_unwrap_type_text(target_type_name, buf, sizeof(buf));
    if (!t) return 0;
    to = mc_scalar_class_from_type_name(t);
    if (to == MC_SC_F64) {
        if (from == MC_SC_F32 || from == MC_SC_F64) {
            if (from == MC_SC_F32) {
                if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_s_from_w(0, 0)) != 0) return -1;
                if (mc_emit_a64_insn(&ctx->code, a64_insn_fcvt_d_from_s(0, 0)) != 0) return -1;
                return mc_emit_a64_insn(&ctx->code, a64_insn_fmov_x_from_d(0, 0));
            }
            return 0;
        }
        if (mc_a64_int_to_fp(ctx, 0, from, 1, 0) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, a64_insn_fmov_x_from_d(0, 0));
    }
    if (to == MC_SC_F32) {
        if (from == MC_SC_F64) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(0, 0)) != 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fcvt_s_from_d(0, 0)) != 0) return -1;
            return mc_emit_a64_insn(&ctx->code, a64_insn_fmov_w_from_s(0, 0));
        }
        if (from == MC_SC_F32) return 0;
        if (mc_a64_int_to_fp(ctx, 0, from, 0, 0) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, a64_insn_fmov_w_from_s(0, 0));
    }
    if (to == MC_SC_BOOL) {
        if (from == MC_SC_F32 || from == MC_SC_F64) {
            if (from == MC_SC_F32) {
                if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_s_from_w(0, 0)) != 0) return -1;
                if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp_zero(0, 0)) != 0) return -1;
            } else {
                if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(0, 0)) != 0) return -1;
                if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp_zero(0, 1)) != 0) return -1;
            }
            /* NE | VS: NaN is truthy (unordered sets V=1 but Z=1, so plain NE
             * alone would make NaN false).  This matches the x86 path, which
             * converts to an integer and tests non-zero. */
            if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, A64_COND_NE)) != 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(1, 6 /* VS */)) != 0) return -1;
            return mc_emit_a64_insn(&ctx->code, a64_insn_orr_reg(0, 0, 1));
        }
        if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(0)) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, A64_COND_NE));
    }
    if (to == MC_SC_SINT || to == MC_SC_UINT) {
        if (from == MC_SC_F32 || from == MC_SC_F64) {
            int isd = (from == MC_SC_F64);
            if (mc_emit_a64_insn(&ctx->code,
                                 isd ? a64_insn_fmov_d_from_x(0, 0) : a64_insn_fmov_s_from_w(0, 0)) != 0)
                return -1;
            if (mc_a64_fp_to_int(ctx, 0, isd, to) != 0) return -1;
        }
        return mc_emit_a64_extend_acc_for_type(ctx, t, to == MC_SC_SINT);
    }
    return 0;
}

/* Binary arithmetic/logical operation on the AArch64 accumulator convention
 * (left in X1, right in X0 -> result in X0). */
static int mc_emit_binary_reg_op_a64(McCtx *ctx, const char *op,
                                     McScalarClass lc, McScalarClass rc) {
    int is_signed;
    int lf, rf;
    if (!ctx || !op) return -1;
    lf = (lc == MC_SC_F32 || lc == MC_SC_F64);
    rf = (rc == MC_SC_F32 || rc == MC_SC_F64);
    if (lf || rf) {
        /* The wider floating operand wins; a single plus an integer stays single. */
        int is_double = (lc == MC_SC_F64 || rc == MC_SC_F64);
        if (strcmp(op, "+") != 0 && strcmp(op, "-") != 0 &&
            strcmp(op, "*") != 0 && strcmp(op, "÷") != 0)
            return -1;  /* bitwise/shift on floats is not a value; caller diagnoses */
        if (mc_a64_int_to_fp(ctx, 1, lc, is_double, 0) != 0) return -1;
        if (mc_a64_int_to_fp(ctx, 0, rc, is_double, 1) != 0) return -1;
        if (strcmp(op, "+") == 0) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fadd(0, 0, 1, is_double)) != 0) return -1;
        } else if (strcmp(op, "-") == 0) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fsub(0, 0, 1, is_double)) != 0) return -1;
        } else if (strcmp(op, "*") == 0) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fmul(0, 0, 1, is_double)) != 0) return -1;
        } else {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fdiv(0, 0, 1, is_double)) != 0) return -1;
        }
        return mc_emit_a64_insn(&ctx->code,
                                is_double ? a64_insn_fmov_x_from_d(0, 0)
                                          : a64_insn_fmov_w_from_s(0, 0));
    }
    is_signed = mc_scalar_op_signedness(lc, rc);
    if (strcmp(op, "+") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_add_reg(0, 1, 0));
    if (strcmp(op, "-") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_sub_reg(0, 1, 0));
    if (strcmp(op, "*") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_mul(0, 1, 0));
    if (strcmp(op, "÷") == 0)
        return mc_emit_a64_insn(&ctx->code,
                                is_signed ? a64_insn_sdiv(0, 1, 0)
                                          : a64_insn_udiv_reg(0, 1, 0));
    if (strcmp(op, "%") == 0) {
        /* X9 = left ÷ right; X0 = left - X9 * right */
        if (mc_emit_a64_insn(&ctx->code,
                             is_signed ? a64_insn_sdiv(9, 1, 0)
                                       : a64_insn_udiv_reg(9, 1, 0)) != 0) return -1;
        return mc_emit_a64_insn(&ctx->code, a64_insn_msub_reg(0, 1, 9, 0));
    }
    if (strcmp(op, "&") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_and_reg(0, 1, 0));
    if (strcmp(op, "|") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_orr_reg(0, 1, 0));
    if (strcmp(op, "^") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_eor_reg(0, 1, 0));
    if (strcmp(op, "<<") == 0)
        return mc_emit_a64_insn(&ctx->code, a64_insn_lslv(0, 1, 0));
    if (strcmp(op, ">>") == 0)
        return mc_emit_a64_insn(&ctx->code,
                                lc == MC_SC_SINT ? a64_insn_asrv(0, 1, 0)
                                                 : a64_insn_lsrv(0, 1, 0));
    return -1;
}

static int mc_emit_expr_a64(McCtx *ctx, ASTNode *expr) {
    const char *op;
    if (!ctx || !expr) return mc_emit_mov_acc_imm(ctx, 0);

    switch (expr->type) {
        case AST_LITERAL:
            if (expr->data.literal.is_float) {
                /* A float literal's VALUE is its IEEE-754 bit pattern in the
                 * accumulator (all FP arithmetic here is bit-in/bit-out).  The
                 * old `(int64_t)float_value` truncated 1.5 to 1 -- silently, and
                 * the result was then used as an integer by every operator. */
                union { double d; uint64_t u; } bits;
                bits.d = expr->data.literal.value.float_value;
                return mc_emit_mov_acc_imm(ctx, (int64_t)bits.u);
            }
            if (expr->data.literal.is_string && expr->data.literal.value.str_value) {
                return mc_emit_cstring_ptr(ctx, expr->data.literal.value.str_value);
            }
            return mc_emit_mov_acc_imm(ctx, expr->data.literal.value.int_value);
        case AST_IMPLICIT_PARAM:
            return mc_emit_mov_acc_arg(ctx, expr->data.implicit_param.index);
        case AST_IDENT: {
            const char *name = expr->data.ident.name;
            McSymbol *sym;
            char reg_name[64];
            int reg_id;
            if (!name) return mc_emit_mov_acc_imm(ctx, 0);
            sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
            if (sym) {
                if (sym->kind == MC_SYM_PARAM) return mc_emit_mov_acc_arg(ctx, sym->param_index);
                if (sym->kind == MC_SYM_STACK) return mc_emit_load_acc_from_stack(ctx, sym->stack_offset);
                if (sym->kind == MC_SYM_REG_ALIAS) return mc_emit_mov_acc_from_reg_id(ctx, sym->reg_id);
            }
            sym = mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, name);
            if (sym && sym->kind == MC_SYM_CONST) return mc_emit_mov_acc_imm(ctx, (int64_t)sym->const_value);

            /* AArch64 global read: truth-backed and PulseMemory-backed scalars are
             * addresses too.  This path used to fall through to `mov x0,#0`, so a
             * global read compiled to zero on every AArch64 target (SD-5 only
             * covered the x86-64 path). */
            sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, name);
            if (sym && (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM)) {
                uint32_t width = mc_type_size_from_name(ctx, sym->type_name);
                if (width == 0 || width > 8) width = 8;
                if (mc_emit_global_addr(ctx, sym, 0) != 0) return -1;
                return mc_emit_load_acc_from_rax_disp(ctx, 0, width);
            }

            reg_id = mc_a64_reg_id_from_name(name);
            if (reg_id >= 0) return mc_emit_mov_acc_from_reg_id(ctx, reg_id);
            if (mc_parse_reg_pseudo_any(name, reg_name, sizeof(reg_name)) == 0) {
                reg_id = mc_a64_reg_id_from_name(reg_name);
                if (reg_id >= 0) return mc_emit_mov_acc_from_reg_id(ctx, reg_id);
            }
            
            /* 工业级 AArch64 符号重定位检查：判断标识符是否是本地函数，若是则直接通过 PC 相对 ADR 寻址 */
            uint64_t func_off = 0;
            if (mc_ctx_find_func(ctx, name, &func_off) == 0) {
                int64_t disp = (int64_t)func_off - (int64_t)ctx->code.size;
                if (disp < -(1 << 20) || disp >= (1 << 20)) return -1;
                return mc_emit_a64_insn(&ctx->code, a64_insn_adr(0, (int32_t)disp));
            }
            return mc_emit_mov_acc_imm(ctx, 0);
        }
        case AST_REFERENCE: {
            ASTNode *operand = expr->data.reference.operand;
            if (!operand) return mc_emit_mov_acc_imm(ctx, 0);
            if (operand->type == AST_ACCESS && operand->data.access.member &&
                strcmp(operand->data.access.member, "[index]") == 0) {
                return mc_emit_indexed_address(ctx, operand);
            }
            if (operand->type == AST_ACCESS) {
                const char *ft = NULL;
                uint32_t fs = 0;
                return mc_emit_a64_address_of_access(ctx, operand, &ft, &fs);
            }
            if (operand->type == AST_IDENT && operand->data.ident.name) {
                McSymbol *sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count,
                                               operand->data.ident.name);
                if (sym) {
                    if (sym->kind == MC_SYM_STACK)
                        return mc_emit_a64_stack_addr(ctx, 0, sym->stack_offset);
                    if (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM)
                        return mc_emit_global_addr(ctx, sym, 0);
                }
                sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count,
                                     operand->data.ident.name);
                if (sym && (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM))
                    return mc_emit_global_addr(ctx, sym, 0);
            }
            return mc_emit_mov_acc_imm(ctx, 0);
        }
        case AST_TYPECAST: {
            McScalarClass from = mc_expr_scalar_class(ctx, expr->data.typecast.expr);
            if (mc_emit_expr(ctx, expr->data.typecast.expr) != 0) return -1;
            if (expr->data.typecast.target_type &&
                expr->data.typecast.target_type->type == AST_TYPE &&
                expr->data.typecast.target_type->data.type.name) {
                return mc_emit_cast_acc_to_type_a64(
                    ctx, from, expr->data.typecast.target_type->data.type.name);
            }
            return 0;
        }
        case AST_UNARY_OP:
            op = expr->data.unary_op.op;
            if (strcmp(op, "&") == 0) {
                ASTNode *operand = expr->data.unary_op.operand;
                if (operand && operand->type == AST_ACCESS &&
                    operand->data.access.member &&
                    strcmp(operand->data.access.member, "[index]") == 0) {
                    return mc_emit_indexed_address(ctx, operand);
                }
                if (operand && operand->type == AST_ACCESS) {
                    const char *ft = NULL;
                    uint32_t fs = 0;
                    return mc_emit_a64_address_of_access(ctx, operand, &ft, &fs);
                }
                if (operand && operand->type == AST_IDENT && operand->data.ident.name) {
                    McSymbol *sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count,
                                                   operand->data.ident.name);
                    if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count,
                                                   operand->data.ident.name);
                    if (sym) return mc_symbol_base_addr_to_rax(ctx, sym);
                }
                return mc_emit_mov_acc_imm(ctx, 0);
            }
            if (mc_emit_expr(ctx, expr->data.unary_op.operand) != 0) return -1;
            if (strcmp(op, "*") == 0) {
                /* SD-1: a narrow pointee must load narrow (see mc_emit_deref_load),
                 * and a *signed* narrow pointee must load sign-extended. */
                uint32_t dw = mc_deref_scalar_width(ctx, expr->data.unary_op.operand);
                const char *pt = mc_pointer_pointee_name(ctx, expr->data.unary_op.operand);
                if (mc_emit_deref_load(ctx, dw) != 0) return -1;
                if (pt && mc_type_name_is_signed_int(pt))
                    return mc_emit_a64_extend_acc_for_type(ctx, pt, 1);
                return 0;
            }
            if (strcmp(op, "-") == 0) {
                int fwidth = mc_expr_float_width(ctx, expr->data.unary_op.operand);
                if (fwidth) {
                    /* Floating negation flips the sign bit (FNEG), never the
                     * integer two's-complement negation. */
                    if (mc_emit_a64_insn(&ctx->code,
                                         fwidth == 8 ? a64_insn_fmov_d_from_x(0, 0)
                                                     : a64_insn_fmov_s_from_w(0, 0)) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code, a64_insn_fneg(0, 0, fwidth == 8)) != 0) return -1;
                    return mc_emit_a64_insn(&ctx->code,
                                            fwidth == 8 ? a64_insn_fmov_x_from_d(0, 0)
                                                        : a64_insn_fmov_w_from_s(0, 0));
                }
                return mc_emit_a64_insn(&ctx->code, a64_insn_sub_reg(0, 31, 0));
            }
            if (strcmp(op, "~") == 0) {
                if (mc_expr_float_width(ctx, expr->data.unary_op.operand)) {
                    mc_error(ctx, expr, "operator '~' is not defined for floating point");
                    return -1;
                }
                if (mc_emit_a64_move_reg(ctx, 1, 0) != 0) return -1;
                if (mc_emit_mov_acc_imm(ctx, -1) != 0) return -1;
                return mc_emit_a64_insn(&ctx->code, a64_insn_eor_reg(0, 1, 0));
            }
            if (strcmp(op, "!") == 0) {
                int fwidth = mc_expr_float_width(ctx, expr->data.unary_op.operand);
                if (fwidth) {
                    /* Floating truthiness: true iff the value is not 0.0 (and not
                     * NaN); `!x` => (x == 0.0). */
                    if (mc_emit_a64_insn(&ctx->code,
                                         fwidth == 8 ? a64_insn_fmov_d_from_x(0, 0)
                                                     : a64_insn_fmov_s_from_w(0, 0)) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp_zero(0, fwidth == 8)) != 0) return -1;
                    /* EQ & VC => ordered zero */
                    if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, 0)) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(1, 7 /*VC*/)) != 0) return -1;
                    return mc_emit_a64_insn(&ctx->code, a64_insn_and_reg(0, 0, 1));
                }
                {
                    int l_true = mc_new_label(ctx);
                    int l_end = mc_new_label(ctx);
                    if (l_true < 0 || l_end < 0) return -1;
                    if (mc_emit_jz_label(ctx, l_true) != 0) return -1;
                    if (mc_emit_mov_acc_imm(ctx, 0) != 0) return -1;
                    if (mc_emit_jmp_label(ctx, l_end) != 0) return -1;
                    if (mc_bind_label(ctx, l_true) != 0) return -1;
                    if (mc_emit_mov_acc_imm(ctx, 1) != 0) return -1;
                    return mc_bind_label(ctx, l_end);
                }
            }
            return 0;
        case AST_BINARY_OP: {
            int cond = -1;
            op = expr->data.binary_op.op;
            if (mc_emit_expr(ctx, expr->data.binary_op.left) != 0) return -1;
            if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
            if (mc_emit_expr(ctx, expr->data.binary_op.right) != 0) return -1;
            if (mc_emit_a64_pop_reg(ctx, 1) != 0) return -1;
            if (expr->data.binary_op.left->type == AST_PBIT_SLICE && expr->data.binary_op.right->type == AST_PBIT_SLICE && (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0)) {
                ASTNode *l_slice = expr->data.binary_op.left;
                ASTNode *r_slice = expr->data.binary_op.right;
                McSymbol *l_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, l_slice->data.pbit_slice.object->data.ident.name);
                McSymbol *r_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, r_slice->data.pbit_slice.object->data.ident.name);
                if (!l_sym || !r_sym) return -1;
                if (mc_emit_load_acc_from_stack(ctx, l_sym->stack_offset + 16) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push left size
                if (mc_emit_load_acc_from_stack(ctx, l_sym->stack_offset) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push left start
                
                if (mc_emit_load_acc_from_stack(ctx, r_sym->stack_offset + 16) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push right size
                if (mc_emit_load_acc_from_stack(ctx, r_sym->stack_offset) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push right start
                
                if (mc_emit_u8(&ctx->code, 0x5E) != 0) return -1; // pop rsi (r_start)
                if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (r_size)
                if (mc_emit_u8(&ctx->code, 0x5F) != 0) return -1; // pop rdi (l_start)
                if (mc_emit_u8(&ctx->code, 0x58) != 0) return -1; // pop rax (l_size)
                
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x39) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
                int l_fail = mc_new_label(ctx);
                if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
                size_t jne_off = ctx->code.size;
                if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
                if (mc_add_branch_fixup(ctx, l_fail, jne_off, 4) != 0) return -1;
                
                if (mc_emit_u8(&ctx->code, 0xF3) != 0 || mc_emit_u8(&ctx->code, 0xA6) != 0) return -1; // repe cmpsb
                if (strcmp(op, "==") == 0) {
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x94) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                } else {
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x95) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                }
                if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                
                int l_end = mc_new_label(ctx);
                if (mc_emit_jmp_label(ctx, l_end) != 0) return -1;
                if (mc_bind_label(ctx, l_fail) != 0) return -1;
                if (strcmp(op, "==") == 0) {
                    if (mc_emit_mov_acc_imm(ctx, 0) != 0) return -1;
                } else {
                    if (mc_emit_mov_acc_imm(ctx, 1) != 0) return -1;
                }
                if (mc_bind_label(ctx, l_end) != 0) return -1;
                return 0;
            }

            {
                /* Arithmetic/logical ops: type-directed (signedness + floating
                 * point).  The helper keeps the X1 = left / X0 = right / result
                 * in X0 convention. */
                McScalarClass lc = mc_expr_scalar_class(ctx, expr->data.binary_op.left);
                McScalarClass rc = mc_expr_scalar_class(ctx, expr->data.binary_op.right);
                if (strcmp(op, "+") == 0 || strcmp(op, "-") == 0 ||
                    strcmp(op, "*") == 0 || strcmp(op, "÷") == 0 ||
                    strcmp(op, "%") == 0 || strcmp(op, "&") == 0 ||
                    strcmp(op, "|") == 0 || strcmp(op, "^") == 0 ||
                    strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0) {
                    int rc2 = mc_emit_binary_reg_op_a64(ctx, op, lc, rc);
                    if (rc2 != 0) {
                        if (ctx->err[0] == '\0') {
                            mc_error(ctx, expr,
                                     "operator '%s' is not defined for this operand type "
                                     "(floating point supports +, -, *, ÷ and comparisons)",
                                     op);
                        }
                        return -1;
                    }
                    return 0;
                }
            }
            if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
                McScalarClass llc = mc_expr_scalar_class(ctx, expr->data.binary_op.left);
                McScalarClass rrc = mc_expr_scalar_class(ctx, expr->data.binary_op.right);
                if (llc == MC_SC_F32 || llc == MC_SC_F64 ||
                    rrc == MC_SC_F32 || rrc == MC_SC_F64) {
                    /* The Bool cast of the right operand uses X1 as a scratch
                     * register, so the raw left operand must be saved BEFORE it
                     * runs (otherwise X1 stops being the left value at all). */
                    if (mc_emit_a64_push_reg(ctx, 1) != 0) return -1;   /* save raw left */
                    if (rrc == MC_SC_F32 || rrc == MC_SC_F64) {
                        if (mc_emit_cast_acc_to_type_a64(ctx, rrc, "Bool") != 0) return -1;
                    }
                    if (mc_emit_a64_move_reg(ctx, 2, 0) != 0) return -1; /* X2 = right bool */
                    if (mc_emit_a64_pop_reg(ctx, 1) != 0) return -1;     /* restore raw left */
                    if (llc == MC_SC_F32 || llc == MC_SC_F64) {
                        if (mc_emit_a64_move_reg(ctx, 0, 1) != 0) return -1;
                        if (mc_emit_cast_acc_to_type_a64(ctx, llc, "Bool") != 0) return -1;
                        if (mc_emit_a64_move_reg(ctx, 1, 0) != 0) return -1;
                    }
                    if (mc_emit_a64_move_reg(ctx, 0, 2) != 0) return -1; /* X0 = right bool */
                }
                if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(1)) != 0) return -1;
                if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(1, A64_COND_NE)) != 0) return -1;
                if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(0)) != 0) return -1;
                if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, A64_COND_NE)) != 0) return -1;
                if (strcmp(op, "&&") == 0) {
                    return mc_emit_a64_insn(&ctx->code, a64_insn_and_reg(0, 1, 0));
                }
                return mc_emit_a64_insn(&ctx->code, a64_insn_orr_reg(0, 1, 0));
            }
            if (strcmp(op, "??") == 0) {
                /* Null coalesce：nil 在本语言里就是 0，所以 `a ?? b` =
                 * (a != 0) ? a : b。协议把左操作数放在 X1、右操作数放在
                 * 累加器 X0 —— CSEL 在左操作数为 nil 时保留右操作数，
                 * 否则取左操作数：
                 *   CMP  X1, #0
                 *   CSEL X0, X1, X0, NE */
                if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(1)) != 0) return -1;
                return mc_emit_a64_insn(&ctx->code, a64_insn_csel_reg(0, 1, 0, A64_COND_NE));
            }

            /* Relational/equality comparisons: type-directed.  Signed integer
             * types use LT/LE/GT/GE; unsigned types use LO/LS/HI/HS; floating
             * point uses FCMP plus an ordered mask so NaN compares false for
             * <, <=, >, >= and == (and true for !=), as IEEE-754 requires. */
            if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
                strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
                strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
                McScalarClass lc = mc_expr_scalar_class(ctx, expr->data.binary_op.left);
                McScalarClass rc = mc_expr_scalar_class(ctx, expr->data.binary_op.right);
                if (lc == MC_SC_F32 || lc == MC_SC_F64 ||
                    rc == MC_SC_F32 || rc == MC_SC_F64) {
                    int is_double = (lc == MC_SC_F64 || rc == MC_SC_F64);
                    if (mc_a64_int_to_fp(ctx, 1, lc, is_double, 0) != 0) return -1;
                    if (mc_a64_int_to_fp(ctx, 0, rc, is_double, 1) != 0) return -1;
                    if (mc_emit_a64_insn(&ctx->code,
                                         a64_insn_fcmp(0, 1, is_double)) != 0) return -1;
                    if (strcmp(op, "==") == 0) {
                        /* EQ & VC: unordered sets Z=1, so the VC mask is required. */
                        if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, 0)) != 0) return -1;
                        if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(1, 7 /*VC*/)) != 0) return -1;
                        return mc_emit_a64_insn(&ctx->code, a64_insn_and_reg(0, 0, 1));
                    }
                    if (strcmp(op, "!=") == 0) {
                        /* NE | VS: NaN is unequal to everything. */
                        if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, 1)) != 0) return -1;
                        if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(1, 6 /*VS*/)) != 0) return -1;
                        return mc_emit_a64_insn(&ctx->code, a64_insn_orr_reg(0, 0, 1));
                    }
                    if (strcmp(op, "<") == 0) {
                        /* MI is N=1: true only for ordered "less than". */
                        return mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, 4 /*MI*/));
                    }
                    if (strcmp(op, "<=") == 0) {
                        /* LE is also true for unordered; mask with VC. */
                        if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, 13 /*LE*/)) != 0) return -1;
                        if (mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(1, 7 /*VC*/)) != 0) return -1;
                        return mc_emit_a64_insn(&ctx->code, a64_insn_and_reg(0, 0, 1));
                    }
                    if (strcmp(op, ">") == 0) {
                        return mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, 12 /*GT*/));
                    }
                    return mc_emit_a64_insn(&ctx->code, a64_insn_cset_reg(0, 10 /*GE*/));
                }
                {
                    int is_signed = mc_scalar_op_signedness(lc, rc);
                    if (strcmp(op, "==") == 0) cond = 0;
                    else if (strcmp(op, "!=") == 0) cond = 1;
                    else if (strcmp(op, "<") == 0) cond = is_signed ? 11 : 3;
                    else if (strcmp(op, "<=") == 0) cond = is_signed ? 13 : 9;
                    else if (strcmp(op, ">") == 0) cond = is_signed ? 12 : 8;
                    else cond = is_signed ? 10 : 2;
                }
                if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(1, 0)) != 0) return -1;
                return mc_emit_a64_bool_from_cond(ctx, cond);
            }
            {
                /* §8.1.4（x86 分派早有此规则）：没有任何分支认领的运算符
                 * 不得静默通过。旧的 `return 0` 把运算符连同左操作数一起
                 * 丢掉、把右操作数当结果留下 —— 无诊断、无缺失字节可寻。 */
                mc_error(ctx, expr, "Unsupported binary operator '%s'", op);
                return -1;
            }
        }
        case AST_ACCESS: {
            char full_path[256];
            if (expr->data.access.member &&
                strcmp(expr->data.access.member, "[index]") == 0) {
                uint32_t width = mc_access_index_elem_size(ctx, expr);
                const char *etype = mc_access_runtime_type_name(ctx, expr);
                if (mc_emit_indexed_address(ctx, expr) != 0) return -1;
                if (mc_emit_deref_load(ctx, width) != 0) return -1;
                if (mc_type_name_is_signed_int(etype))
                    return mc_emit_a64_extend_acc_for_type(ctx, etype, 1);
                return 0;
            }
            if (mc_build_access_path(expr, full_path, sizeof(full_path)) == 0) {
                const char *tail = strrchr(full_path, '/');
                tail = tail ? tail + 1 : full_path;
                if (strcmp(full_path, "CPU/Flags/Value") == 0) {
                    return mc_emit_a64_insn(&ctx->code, A64_INSN_MRS_NZCV_X0);
                }
                if (strstr(full_path, "CPU/Current/Control/") == full_path) {
                    return mc_emit_a64_sysreg_read(tail, ctx);
                }
            }
            {
                /* Nested member reads (`p\rect\x`) resolve the whole path: the
                 * base helper materialises p\rect's address (including its
                 * offset) before \x's own offset is applied.  The old
                 * single-level lookup only accepted AST_IDENT bases and fell
                 * through to `load 0` for anything deeper. */
                McStructInfo *base_struct = NULL;
                McStructField *resolved = NULL;
                if (mc_emit_a64_struct_base(ctx, expr->data.access.object, &base_struct) == 0 &&
                    base_struct && expr->data.access.member) {
                    resolved = mc_find_struct_field(base_struct, expr->data.access.member);
                    if (resolved) {
                        int access_width = (int)mc_a64_field_access_width(resolved->size);
                        if (mc_emit_a64_memop_disp(ctx, 1, 0, 0,
                                                   (int32_t)resolved->offset, access_width) != 0)
                            return -1;
                        if (mc_type_name_is_signed_int(resolved->type_name))
                            return mc_emit_a64_extend_acc_for_type(ctx, resolved->type_name, 1);
                        return 0;
                    }
                }
            }
            mc_error(ctx, expr,
                     "Cannot read field '%s': its base is not a variable/pointer whose "
                     "struct layout is known on this target",
                     expr->data.access.member ? expr->data.access.member : "?");
            return -1;
        }
        case AST_CALL: {
            int i;
            int max_reg_args;
            /* E-0.1: the ICC slot is an x86-64 SYSCALL door (0F 05 plus NOP padding).
             * There is no AArch64 equivalent in the frozen ABI, so
             * a named EightCC intent call on AArch64 is refused rather than silently
             * lowered to something that is not an ICC call. */
            if (expr->data.call.func && expr->data.call.func->type == AST_IDENT &&
                expr->data.call.func->data.ident.name) {
                const char *icc_name = expr->data.call.func->data.ident.name;
                if (strncmp(icc_name, "Fsh/", 4) == 0) icc_name += 4;
                if (abi_eightcc_lookup(icc_name) != NULL) {
                    mc_error(ctx, expr,
                             "ICC call '%s' is only defined for x86-64 (the 6-byte ICC slot is an "
                             "x86-64 gate); this target is AArch64",
                             expr->data.call.func->data.ident.name);
                    return -1;
                }
                if (mc_builtin_call_is(icc_name, "win/call")) {
                    mc_error(ctx, expr,
                             "`win/call` is the Microsoft x64 C ABI and is not available "
                             "on AArch64; use `darwin/call` for AAPCS64");
                    return -1;
                }
            }
            if (expr->data.call.func && expr->data.call.func->type == AST_IDENT &&
                expr->data.call.func->data.ident.name) {
                const char *callee_name = expr->data.call.func->data.ident.name;
                if (strcmp(callee_name, "cast") == 0 ||
                    strcmp(callee_name, "ptr") == 0 ||
                    strncmp(callee_name, "cast<", 5) == 0 ||
                    strncmp(callee_name, "ptr<", 4) == 0) {
                    if (expr->data.call.arg_count >= 1 && expr->data.call.args && expr->data.call.args[0]) {
                        return mc_emit_expr(ctx, expr->data.call.args[0]);
                    }
                    return mc_emit_mov_acc_imm(ctx, 0);
                }

                /* `darwin/call` and calls to a dynamic-dylib `extern func` use
                 * the platform AAPCS64 C ABI, not the internal soft-float
                 * convention.  Decided before the generic push/pop lowering,
                 * which passes every scalar in an integer register. */
                if (ctx->target_format == MC_TF_MACOS) {
                    if (mc_builtin_call_is(callee_name, "darwin/call")) {
                        return mc_emit_a64_c_abi_call(
                            ctx, expr, 1, NULL, NULL, NULL,
                            mc_builtin_call_result_class(callee_name, "darwin/call"));
                    }
                    {
                        McExternDecl *ext = codegen_runtime_find_extern(ctx->runtime, callee_name);
                        if (ext && ext->mode != 2) {
                            CodegenHostLibrary *lib =
                                codegen_runtime_find_library(ctx->runtime, ext->dylib);
                            if (!lib || lib->kind != 2) {
                                const McFuncSig *csig = mc_find_func_sig(ctx, callee_name);
                                McScalarClass result =
                                    (csig && csig->return_type)
                                        ? mc_scalar_class_from_type_name(csig->return_type)
                                        : MC_SC_UNKNOWN;
                                return mc_emit_a64_c_abi_call(ctx, expr, 0, csig,
                                                              ext->symbol, ext->dylib, result);
                            }
                        }
                    }
                }
                
                /* 工业级修复：对 ARM64 补充拦截 EXE 和 WSYS 目标的操作系统宿主函数调用映射 */
                if (ctx->target_format == FORMAT_EXE) {
                    const ExeHostCallSpec *host_call = mc_find_exe_host_call(ctx, callee_name);
                    if (host_call) {
                        if (expr->data.call.arg_count < host_call->min_args ||
                            expr->data.call.arg_count > host_call->max_args) {
                            return -1;
                        }
                        if (host_call->dynamic_resolution) {
                            return -1; /* ARM64 dynamic EXE portal call not implemented yet */
                        }
                        return mc_emit_exe_host_call_a64(ctx, host_call->iat_marker, expr);
                    }
                }
                if (ctx->target_format == FORMAT_WSYS) {
                    const ExeHostCallSpec *host_call = mc_find_wsys_host_call(ctx, callee_name);
                    if (host_call) {
                        if (expr->data.call.arg_count < host_call->min_args ||
                            expr->data.call.arg_count > host_call->max_args) {
                            return -1;
                        }
                        if (host_call->dynamic_resolution) {
                            return mc_emit_dynamic_sys_host_call(ctx, host_call->host_name, expr);
                        }
                        return mc_emit_exe_host_call_a64(ctx, host_call->iat_marker, expr);
                    }
                }
                
                if (strcmp(callee_name, "print") == 0) {
                    McPrintArgs pargs;
                    McPrintMode mode = mc_select_print_mode(ctx);
                    int p;
                    if (mc_collect_print_args(expr, &pargs) != 0) return -1;
                    for (p = 0; p < pargs.positional_count; p++) {
                        if (mc_emit_print_arg(ctx, mode, pargs.positional[p]) != 0) return -1;
                        if (p + 1 < pargs.positional_count) {
                            if (pargs.sep_expr) {
                                if (mc_emit_print_arg(ctx, mode, pargs.sep_expr) != 0) return -1;
                            } else {
                                if (mc_emit_print_text(ctx, mode, " ") != 0) return -1;
                            }
                        }
                    }
                    if (pargs.end_expr) {
                        if (mc_emit_print_arg(ctx, mode, pargs.end_expr) != 0) return -1;
                    } else {
                        if (mc_emit_print_text(ctx, mode, "\n") != 0) return -1;
                    }
                    return 0;
                }
                if (strcmp(callee_name, "comp") == 0) {
                    ASTNode *arg0;
                    char tmp[128];
                    if (ctx->target_format != 8 && ctx->target_format != 6) {
                        return -1;
                    }
                    if (expr->data.call.arg_count != 1 || !expr->data.call.args || !expr->data.call.args[0]) {
                        return -1;
                    }
                    arg0 = expr->data.call.args[0];
                    if (mc_ast_literal_is_string(arg0)) {
                        const char *s = arg0->data.literal.value.str_value;
                        return mc_emit_comp_bytes_immediate(ctx, (const uint8_t *)s, strlen(s));
                    }
                    if (arg0->type == AST_LITERAL && arg0->data.literal.is_float) {
                        snprintf(tmp, sizeof(tmp), "%g", arg0->data.literal.value.float_value);
                        return mc_emit_comp_bytes_immediate(ctx, (const uint8_t *)tmp, strlen(tmp));
                    }
                    if (arg0->type == AST_LITERAL && !arg0->data.literal.is_string) {
                        snprintf(tmp, sizeof(tmp), "%lld", (long long)arg0->data.literal.value.int_value);
                        return mc_emit_comp_bytes_immediate(ctx, (const uint8_t *)tmp, strlen(tmp));
                    }
                    return -1;
                }
            }
            max_reg_args = 8;
            {
                const McFuncSig *csig =
                    (expr->data.call.func && expr->data.call.func->type == AST_IDENT)
                        ? mc_find_func_sig(ctx, expr->data.call.func->data.ident.name)
                        : NULL;
                for (i = expr->data.call.arg_count - 1; i >= 0; i--) {
                    if (mc_emit_expr(ctx, expr->data.call.args[i]) != 0) return -1;
                    if (csig && i < csig->param_count &&
                        mc_emit_coerce_acc_to_type(ctx,
                                                   mc_expr_scalar_class(ctx, expr->data.call.args[i]),
                                                   csig->param_types[i]) != 0) return -1;
                    if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
                }
            }
            for (i = 0; i < expr->data.call.arg_count && i < max_reg_args; i++) {
                if (mc_emit_pop_argreg(ctx, i) != 0) return -1;
            }
            if (expr->data.call.func && expr->data.call.func->type == AST_IDENT) {
                int stack_args = expr->data.call.arg_count > max_reg_args ? (expr->data.call.arg_count - max_reg_args) : 0;
                if (mc_emit_call_target(ctx, expr->data.call.func->data.ident.name) != 0) return -1;
                if (stack_args > 0) {
                    int bytes = stack_args * 16;
                    while (bytes > 0) {
                        int chunk = bytes > 4095 ? 4095 : bytes;
                        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, (uint16_t)chunk)) != 0) return -1;
                        bytes -= chunk;
                    }
                }
                return 0;
            }
            return mc_emit_mov_acc_imm(ctx, 0);
        }
        case AST_HW_ISA_CALL:
            if (!ctx->in_hardware_block) {
                mc_error(ctx, expr,
                         "'hardware\\isa\\...' is only valid inside a hardware { } block");
                return -1;
            }
            return mc_emit_hw_isa_param_call_a64(ctx,
                                                 expr->data.hw_isa_call.isa_operation,
                                                 expr->data.hw_isa_call.operands,
                                                 expr->data.hw_isa_call.operand_count);
        case AST_MATCH_STMT:
            mc_error(ctx, expr,
                     "'match' is a statement, not an expression; assign/print inside "
                     "each arm instead");
            return -1;
        default:
            return mc_emit_mov_acc_imm(ctx, 0);
    }
}

/* ============================================================================
 * `for <name> in <start>..<end> { ... }`  (and the exclusive `..<` form)
 *
 * C-style `for(;;)` is not part of the language and its parser support is gone.
 * The iterator form is lowered to:
 *
 *     var_slot  = start          (evaluated once, before the variable is bound)
 *     limit_slot= end
 *   head:
 *     if var (>/>=) limit -> break
 *     body
 *   cont:
 *     var = var + 1
 *     jmp head
 *   break:
 *
 * The range bounds are integer expressions; the loop variable is Int64 when
 * either bound is signed and UInt64 otherwise (usual arithmetic conversions),
 * so `for i in -3..3` really counts through zero.  The loop variable is a fresh
 * stack slot; it shadows a same-named local only for the body and nested loops
 * get their own slot (restoring the outer binding on exit).
 * ========================================================================== */
static int mc_for_bind_name(McCtx *ctx, const char *name, int32_t off,
                            const char *type_name, McSymbol *saved, int *index_out) {
    McSymbol *existing;
    McSymbol sym;
    if (!ctx || !name || !saved || !index_out) return -1;
    existing = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
    if (existing) {
        *saved = *existing;
        existing->kind = MC_SYM_STACK;
        existing->stack_offset = off;
        /* Borrow the internal symbol's type string: it outlives the loop and is
         * restored together with the rest of the saved symbol. */
        existing->type_name = (char *)type_name;
        *index_out = (int)(existing - ctx->local_symbols);
        return 0;   /* pre-existing binding, only shadowed */
    }
    memset(&sym, 0, sizeof(sym));
    sym.name = (char *)name;
    sym.kind = MC_SYM_STACK;
    sym.stack_offset = off;
    sym.type_name = (char *)type_name;
    if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
    *index_out = (int)ctx->local_symbol_count - 1;
    return 1;       /* newly created binding (must be removed afterwards) */
}

static void mc_for_restore_name(McCtx *ctx, int created, int index,
                                const McSymbol *saved) {
    if (!ctx || index < 0 || (size_t)index >= ctx->local_symbol_count) return;
    if (!created) {
        ctx->local_symbols[index] = *saved;
        return;
    }
    free(ctx->local_symbols[index].name);
    free(ctx->local_symbols[index].type_name);
    if ((size_t)index + 1 < ctx->local_symbol_count) {
        memmove(&ctx->local_symbols[index], &ctx->local_symbols[index + 1],
                (ctx->local_symbol_count - (size_t)index - 1) * sizeof(McSymbol));
    }
    ctx->local_symbol_count--;
}

static int mc_emit_for_stmt(McCtx *ctx, ASTNode *stmt) {
    ASTNode *iterable, *start, *end, *body;
    McSymbol *var_sym;
    McSymbol saved;
    int bound_kind, var_index;
    int32_t var_off, limit_off;
    McScalarClass sc, ec;
    int is_signed;
    int x64;
    const char *loop_type;
    char internal[64];
    int l_head, l_cont, l_break;
    int saved_break, saved_continue;

    if (!ctx || !stmt || stmt->type != AST_FOR_STMT) return -1;
    body = stmt->data.for_stmt.body;
    iterable = stmt->data.for_stmt.iterable;
    if (!stmt->data.for_stmt.variable || !body || !iterable) {
        mc_error(ctx, stmt, "malformed for loop (missing variable, range or body)");
        return -1;
    }
    if (iterable->type != AST_RANGE) {
        mc_error(ctx, stmt,
                 "'for ... in' supports only an integer range: write "
                 "`for i in <start>..<end>` (inclusive) or `<start>..<end` "
                 "(exclusive)");
        return -1;
    }
    start = iterable->data.range.start;
    end = iterable->data.range.end;
    if (!start || !end) {
        mc_error(ctx, stmt, "the for-range is missing a start or end bound");
        return -1;
    }
    sc = mc_expr_scalar_class(ctx, start);
    ec = mc_expr_scalar_class(ctx, end);
    if (sc == MC_SC_F32 || sc == MC_SC_F64 || ec == MC_SC_F32 || ec == MC_SC_F64) {
        mc_error(ctx, stmt, "for-range bounds must be integers, not floating point");
        return -1;
    }
    is_signed = mc_scalar_op_signedness(sc, ec);
    loop_type = is_signed ? "Int64" : "UInt64";
    x64 = mc_is_x64(ctx);

    /* The planner reserved an internal slot for the value and one for the
     * limit (immediately below it). */
    snprintf(internal, sizeof(internal), "$for$%p", (void *)stmt);
    var_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, internal);
    if (!var_sym || var_sym->kind != MC_SYM_STACK) {
        mc_error(ctx, stmt, "internal error: for-loop slot was not planned");
        return -1;
    }
    if (!var_sym->type_name || strcmp(var_sym->type_name, loop_type) != 0) {
        free(var_sym->type_name);
        var_sym->type_name = strdup(loop_type);
        if (!var_sym->type_name) return -1;
    }
    var_off = var_sym->stack_offset;
    limit_off = var_off - 8;

    /* Bounds are evaluated BEFORE the loop variable shadows anything, so
     * `for i in 0..i` uses the outer `i`. */
    if (mc_emit_expr(ctx, start) != 0) return -1;
    if (mc_emit_coerce_acc_to_type(ctx, sc, loop_type) != 0) return -1;
    if (mc_is_aarch64(ctx)) {
        if (mc_emit_a64_memop_disp(ctx, 0, 0, 29, var_off, 8) != 0) return -1;
    } else {
        if (mc_emit_store_acc_to_stack(ctx, var_off) != 0) return -1;
    }
    if (mc_emit_expr(ctx, end) != 0) return -1;
    if (mc_emit_coerce_acc_to_type(ctx, ec, loop_type) != 0) return -1;
    if (mc_is_aarch64(ctx)) {
        if (mc_emit_a64_memop_disp(ctx, 0, 0, 29, limit_off, 8) != 0) return -1;
    } else {
        if (mc_emit_store_acc_to_stack(ctx, limit_off) != 0) return -1;
    }

    bound_kind = mc_for_bind_name(ctx, stmt->data.for_stmt.variable, var_off,
                                  var_sym->type_name, &saved, &var_index);
    if (bound_kind < 0) return -1;

    l_head = mc_new_label(ctx);
    l_cont = mc_new_label(ctx);
    l_break = mc_new_label(ctx);
    if (l_head < 0 || l_cont < 0 || l_break < 0) {
        mc_for_restore_name(ctx, bound_kind, var_index, &saved);
        return -1;
    }
    saved_break = ctx->break_label;
    saved_continue = ctx->continue_label;
    ctx->break_label = l_break;
    ctx->continue_label = l_cont;

    if (mc_bind_label(ctx, l_head) != 0) goto for_fail;

    if (mc_is_aarch64(ctx)) {
        int cond = iterable->data.range.inclusive
                       ? (is_signed ? 12 /* GT */ : 8 /* HI */)
                       : (is_signed ? 10 /* GE */ : 2 /* HS */);
        if (mc_emit_a64_memop_disp(ctx, 1, 1, 29, var_off, 8) != 0) goto for_fail;
        if (mc_emit_a64_memop_disp(ctx, 1, 0, 29, limit_off, 8) != 0) goto for_fail;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(1, 0)) != 0) goto for_fail;
        if (mc_emit_a64_bcond_label(ctx, cond, l_break) != 0) goto for_fail;
    } else {
        uint8_t cc = iterable->data.range.inclusive
                         ? (is_signed ? 0x0F /* greater */ : 0x07 /* above */)
                         : (is_signed ? 0x0D /* ge */ : 0x03 /* ae */);
        if (mc_emit_load_acc_from_stack(ctx, var_off) != 0) goto for_fail;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) goto for_fail;            /* push left */
        if (mc_emit_load_acc_from_stack(ctx, limit_off) != 0) goto for_fail;
        if (mc_emit_u8(&ctx->code, 0x59) != 0) goto for_fail;            /* pop rcx */
        if (x64 && mc_emit_u8(&ctx->code, 0x48) != 0) goto for_fail;
        if (mc_emit_u8(&ctx->code, 0x39) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0)
            goto for_fail;                                                /* cmp rcx, rax */
        if (mc_emit_x86_jcc_label(ctx, cc, l_break) != 0) goto for_fail;
    }

    if (mc_emit_stmt(ctx, body) != 0) goto for_fail;

    if (mc_bind_label(ctx, l_cont) != 0) goto for_fail;
    /* For an inclusive range the last value can be the maximum representable
     * one; incrementing it wraps to 0 and `var <= limit` would stay true
     * forever.  Exit when the current value IS the limit, before incrementing.
     * (Exclusive ranges cannot wrap: their last value is limit-1.) */
    if (iterable->data.range.inclusive) {
        if (mc_is_aarch64(ctx)) {
            if (mc_emit_a64_memop_disp(ctx, 1, 1, 29, var_off, 8) != 0) goto for_fail;
            if (mc_emit_a64_memop_disp(ctx, 1, 0, 29, limit_off, 8) != 0) goto for_fail;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(1, 0)) != 0) goto for_fail;
            if (mc_emit_a64_bcond_label(ctx, 0 /* EQ */, l_break) != 0) goto for_fail;
        } else {
            if (mc_emit_load_acc_from_stack(ctx, var_off) != 0) goto for_fail;
            if (mc_emit_u8(&ctx->code, 0x50) != 0) goto for_fail;
            if (mc_emit_load_acc_from_stack(ctx, limit_off) != 0) goto for_fail;
            if (mc_emit_u8(&ctx->code, 0x59) != 0) goto for_fail;
            if (x64 && mc_emit_u8(&ctx->code, 0x48) != 0) goto for_fail;
            if (mc_emit_u8(&ctx->code, 0x39) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0)
                goto for_fail;
            if (mc_emit_x86_jcc_label(ctx, 0x04 /* E */, l_break) != 0) goto for_fail;
        }
    }
    if (mc_is_aarch64(ctx)) {
        if (mc_emit_a64_memop_disp(ctx, 1, 0, 29, var_off, 8) != 0) goto for_fail;
        if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(0, 0, 1)) != 0) goto for_fail;
        if (mc_emit_a64_memop_disp(ctx, 0, 0, 29, var_off, 8) != 0) goto for_fail;
    } else {
        if (mc_emit_load_acc_from_stack(ctx, var_off) != 0) goto for_fail;
        if (x64 && mc_emit_u8(&ctx->code, 0x48) != 0) goto for_fail;
        if (mc_emit_u8(&ctx->code, 0x83) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0 ||
            mc_emit_u8(&ctx->code, 0x01) != 0) goto for_fail;             /* add rax/ax/eax,1 */
        if (mc_emit_store_acc_to_stack(ctx, var_off) != 0) goto for_fail;
    }
    if (mc_emit_jmp_label(ctx, l_head) != 0) goto for_fail;
    if (mc_bind_label(ctx, l_break) != 0) goto for_fail;

    ctx->break_label = saved_break;
    ctx->continue_label = saved_continue;
    mc_for_restore_name(ctx, bound_kind, var_index, &saved);
    return 0;

for_fail:
    ctx->break_label = saved_break;
    ctx->continue_label = saved_continue;
    mc_for_restore_name(ctx, bound_kind, var_index, &saved);
    return -1;
}

/* ============================================================================
 * `match <subject> { case <p>[, <p>...] => <body>  default => <body> }`
 *
 * The subject is evaluated exactly once into a planner-reserved slot.  Every
 * pattern must be a compile-time integer/enum constant (consts and ABI values
 * fold); the dispatch is a chain of equality tests that jump to the matching
 * arm.  Arms do not fall through and `break` exits the match (the `break` label
 * is repointed for the arm bodies; an inner loop still owns its own label).
 * Floating-point subjects compare numerically (0.0 == -0.0, NaN never matches).
 * ========================================================================== */
static int mc_emit_match_compare(McCtx *ctx, int32_t slot_off, uint64_t constant,
                                 int is_float, int label) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) {
        if (mc_emit_a64_memop_disp(ctx, 1, 1, 29, slot_off, 8) != 0) return -1;  /* X1 = subject */
        if (mc_emit_a64_load_imm_reg(ctx, 0, constant) != 0) return -1;           /* X0 = constant */
        if (is_float) {
            int l_skip = mc_new_label(ctx);
            if (l_skip < 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(0, 1)) != 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(1, 0)) != 0) return -1;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp(0, 1, 1)) != 0) return -1;
            if (mc_emit_a64_bcond_label(ctx, 6 /* VS: unordered (NaN) */, l_skip) != 0) return -1;
            if (mc_emit_a64_bcond_label(ctx, 0 /* EQ */, label) != 0) return -1;
            return mc_bind_label(ctx, l_skip);
        }
        if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(1, 0)) != 0) return -1;
        return mc_emit_a64_bcond_label(ctx, 0 /* EQ */, label);
    }
    if (mc_emit_load_acc_from_stack(ctx, slot_off) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;                 /* push subject */
    if (mc_emit_mov_acc_imm(ctx, (int64_t)constant) != 0) return -1;  /* rax = constant */
    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;                 /* pop rcx = subject */
    if (is_float) {
        int l_skip = mc_new_label(ctx);
        if (l_skip < 0) return -1;
        if (mc_x86_movq_xmm_gpr(ctx, 0, 1, 1) != 0) return -1;        /* xmm0 = subject */
        if (mc_x86_movq_xmm_gpr(ctx, 1, 0, 1) != 0) return -1;        /* xmm1 = constant */
        if (mc_x86_ucomis(ctx, 1, 0, 1) != 0) return -1;
        if (mc_emit_x86_jcc_label(ctx, 0x0A /* P: unordered (NaN) */, l_skip) != 0) return -1;
        if (mc_emit_x86_jcc_label(ctx, 0x04 /* E */, label) != 0) return -1;
        return mc_bind_label(ctx, l_skip);
    }
    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x39) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
    return mc_emit_x86_jcc_label(ctx, 0x04 /* E */, label);
}

static int mc_emit_match_arm_body(McCtx *ctx, ASTNode *case_node) {
    int i;
    if (!ctx || !case_node) return 0;
    for (i = 0; i < case_node->data.switch_case.stmt_count; i++) {
        ASTNode *item = case_node->data.switch_case.statements ?
                            case_node->data.switch_case.statements[i] : NULL;
        if (!item) continue;
        if (mc_emit_stmt(ctx, item) != 0) return -1;
    }
    return 0;
}

static int mc_emit_match_stmt(McCtx *ctx, ASTNode *stmt) {
    ASTNode *subject, *default_case;
    McSymbol *slot;
    char internal[80];
    int32_t slot_off;
    int case_count, i, j;
    int is_float;
    int l_end, l_default = -1;
    int saved_break;
    int *case_labels = NULL;
    int failed = 0;

    if (!ctx || !stmt || stmt->type != AST_MATCH_STMT) return -1;
    subject = stmt->data.match_stmt.expr;
    default_case = stmt->data.match_stmt.default_case;
    case_count = stmt->data.match_stmt.case_count;
    if (!subject) {
        mc_error(ctx, stmt, "match has no subject expression");
        return -1;
    }
    snprintf(internal, sizeof(internal), "$match$%p", (void *)stmt);
    slot = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, internal);
    if (!slot || slot->kind != MC_SYM_STACK) {
        mc_error(ctx, stmt, "internal error: match subject slot was not planned");
        return -1;
    }
    slot_off = slot->stack_offset;
    is_float = mc_expr_float_width(ctx, subject) != 0;
    if (is_float && !mc_is_x64(ctx) && !mc_is_aarch64(ctx)) {
        mc_error(ctx, stmt, "floating-point match requires an x86-64 or AArch64 target");
        return -1;
    }

    if (mc_emit_expr(ctx, subject) != 0) return -1;
    if (is_float) {
        if (mc_emit_coerce_acc_to_type(ctx, mc_expr_scalar_class(ctx, subject), "Double") != 0)
            return -1;
    }
    if (mc_is_aarch64(ctx)) {
        if (mc_emit_a64_memop_disp(ctx, 0, 0, 29, slot_off, 8) != 0) return -1;
    } else {
        if (mc_emit_store_acc_to_stack(ctx, slot_off) != 0) return -1;
    }

    case_labels = (int *)calloc(case_count > 0 ? (size_t)case_count : 1, sizeof(int));
    if (!case_labels) return -1;
    l_end = mc_new_label(ctx);
    if (l_end < 0) { free(case_labels); return -1; }
    if (default_case) {
        l_default = mc_new_label(ctx);
        if (l_default < 0) { free(case_labels); return -1; }
    }
    for (i = 0; i < case_count; i++) {
        case_labels[i] = mc_new_label(ctx);
        if (case_labels[i] < 0) { free(case_labels); return -1; }
    }

    /* Dispatch: one equality test per pattern, jumping to its arm. */
    for (i = 0; i < case_count && !failed; i++) {
        ASTNode *cn = stmt->data.match_stmt.cases ? stmt->data.match_stmt.cases[i] : NULL;
        if (!cn) continue;
        for (j = 0; j < cn->data.switch_case.value_count; j++) {
            ASTNode *pat = cn->data.switch_case.values ? cn->data.switch_case.values[j] : NULL;
            uint64_t constant = 0;
            McScalarClass pc;
            if (!pat) continue;
            if (pat->type == AST_LITERAL && pat->data.literal.is_string) {
                mc_error(ctx, pat, "match patterns must be integer/enum constants, not strings");
                failed = 1;
                break;
            }
            if (mc_eval_const_expr(ctx, pat, &constant) != 0) {
                mc_error(ctx, pat,
                         "match case pattern is not a compile-time constant; match arms "
                         "must be compile-time integer/enum values");
                failed = 1;
                break;
            }
            pc = mc_expr_scalar_class(ctx, pat);
            if (is_float) {
                constant = mc_const_coerce_bits(constant, pc, "Double");
            } else if (pc == MC_SC_F32 || pc == MC_SC_F64) {
                mc_error(ctx, pat,
                         "match subject is an integer but this case pattern is floating point");
                failed = 1;
                break;
            }
            if (mc_emit_match_compare(ctx, slot_off, constant, is_float, case_labels[i]) != 0) {
                failed = 1;
                break;
            }
        }
    }
    if (failed) { free(case_labels); return -1; }
    if (default_case) {
        if (mc_emit_jmp_label(ctx, l_default) != 0) { free(case_labels); return -1; }
    } else {
        if (mc_emit_jmp_label(ctx, l_end) != 0) { free(case_labels); return -1; }
    }

    /* Arm bodies: no fall-through; `break` exits the match. */
    saved_break = ctx->break_label;
    ctx->break_label = l_end;
    for (i = 0; i < case_count && !failed; i++) {
        ASTNode *cn = stmt->data.match_stmt.cases ? stmt->data.match_stmt.cases[i] : NULL;
        if (mc_bind_label(ctx, case_labels[i]) != 0) { failed = 1; break; }
        if (mc_emit_match_arm_body(ctx, cn) != 0) { failed = 1; break; }
        if (mc_emit_jmp_label(ctx, l_end) != 0) { failed = 1; break; }
    }
    if (!failed && default_case) {
        if (mc_bind_label(ctx, l_default) != 0) failed = 1;
        else if (mc_emit_match_arm_body(ctx, default_case) != 0) failed = 1;
    }
    if (!failed && mc_bind_label(ctx, l_end) != 0) failed = 1;
    ctx->break_label = saved_break;
    free(case_labels);
    return failed ? -1 : 0;
}

static int mc_emit_stmt_a64(McCtx *ctx, ASTNode *stmt) {
    int i;
    int l_else;
    int l_end;
    int l_loop;
    int l_break;
    if (!ctx || !stmt) return 0;
    switch (stmt->type) {
        case AST_RETURN_STMT:
            if (stmt->data.return_stmt.value) {
                if (mc_emit_expr(ctx, stmt->data.return_stmt.value) != 0) return -1;
            } else {
                if (mc_emit_mov_acc_imm(ctx, 0) != 0) return -1;
            }
            if (stmt->data.return_stmt.value &&
                mc_emit_coerce_acc_to_type(ctx,
                                           mc_expr_scalar_class(ctx, stmt->data.return_stmt.value),
                                           ctx->current_func_return_type) != 0) return -1;
            /* SD-1: hand back exactly the declared width, never a neighbour's
             * bytes.  A no-op for 64-bit returns and for AArch64 (see
             * mc_emit_truncate_acc_to_type). */
            if (mc_emit_truncate_acc_to_type(ctx, ctx->current_func_return_type) != 0) return -1;
            ctx->has_explicit_return = 1;
            return mc_emit_epilogue(ctx);
        case AST_EXPR_STMT:
            return mc_emit_expr(ctx, stmt->data.assignment.left);
        case AST_VAR_DECL: {
            const char *name = stmt->data.var_decl.name;
            const char *type_name = (stmt->data.var_decl.type && stmt->data.var_decl.type->data.type.name)
                                        ? stmt->data.var_decl.type->data.type.name
                                        : NULL;
            const char *inferred_type = type_name;
            McSymbol sym;
            char reg_name[64];
            int reg_id = -1;
            uint32_t slot_size;
            if (!name) return 0;
            if (!inferred_type && stmt->data.var_decl.init) {
                if (stmt->data.var_decl.init->type == AST_TYPECAST &&
                    stmt->data.var_decl.init->data.typecast.target_type &&
                    stmt->data.var_decl.init->data.typecast.target_type->type == AST_TYPE) {
                    inferred_type = stmt->data.var_decl.init->data.typecast.target_type->data.type.name;
                } else if (stmt->data.var_decl.init->type == AST_CALL &&
                           stmt->data.var_decl.init->data.call.func &&
                           stmt->data.var_decl.init->data.call.func->type == AST_IDENT) {
                    {
                        /* The declared type of `var x = f()` is f's return type --
                         * not f's own name.  Using the name made every inferred
                         * local from a call untyped (the old print() fallback
                         * even documented "types that became a function name"). */
                        const McFuncSig *vsig =
                            mc_find_func_sig(ctx, stmt->data.var_decl.init->data.call.func->data.ident.name);
                        inferred_type = (vsig && vsig->return_type)
                                            ? vsig->return_type
                                            : stmt->data.var_decl.init->data.call.func->data.ident.name;
                    }
                } else if (stmt->data.var_decl.init->type == AST_REFERENCE) {
                    /* SD-3: keep the type of `&x` (local OR global).  Losing it
                     * made `p\field` take the silent offset-0 path. */
                    const char *pt = mc_reference_type_name(ctx, stmt->data.var_decl.init);
                    if (pt) inferred_type = pt;
                } else if (stmt->data.var_decl.init->type == AST_ACCESS) {
                    inferred_type = mc_access_runtime_type_name(ctx, stmt->data.var_decl.init);
                }
            }
            memset(&sym, 0, sizeof(sym));
            sym.name = (char *)name;
            sym.type_name = (char *)inferred_type;
            if (inferred_type && mc_extract_reg_name_from_type(inferred_type, reg_name, sizeof(reg_name)) == 0) {
                reg_id = mc_a64_reg_id_from_name(reg_name);
                if (reg_id >= 0) {
                    sym.kind = MC_SYM_REG_ALIAS;
                    sym.reg_id = reg_id;
                    if (!mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name)) {
                        if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
                    }
                    if (stmt->data.var_decl.init) {
                        if (mc_emit_expr(ctx, stmt->data.var_decl.init) != 0) return -1;
                        return mc_emit_mov_reg_id_from_acc(ctx, reg_id);
                    }
                    return 0;
                }
            }
            if (!mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name)) {
                slot_size = mc_local_slot_size(ctx, inferred_type);
                if (slot_size == 0) return -1;   /* CR-1: rejected array length (mc_error set) */
                ctx->stack_allocated += (int)slot_size;
                sym.kind = MC_SYM_STACK;
                sym.stack_offset = -ctx->stack_allocated;
                if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
            }
            if (stmt->data.var_decl.init) {
                McSymbol *existing = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
                if (!existing || existing->kind != MC_SYM_STACK) return -1;
                if (mc_emit_expr(ctx, stmt->data.var_decl.init) != 0) return -1;
                if (mc_emit_coerce_acc_to_type(ctx,
                                               mc_expr_scalar_class(ctx, stmt->data.var_decl.init),
                                               existing->type_name) != 0) return -1;
                return mc_emit_store_acc_to_stack(ctx, existing->stack_offset);
            }
            return 0;
        }
        case AST_ASSIGNMENT: {
            /* Compound assignment is a genuine read-modify-write; it must be
             * intercepted before any plain-store path. */
            if (mc_assignment_op_is_compound(stmt)) {
                return mc_emit_compound_assignment(ctx, stmt);
            }
            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_PBIT_SLICE) {
                return -1;
            }
            char full_path[256];
            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_ACCESS &&
                mc_build_access_path(stmt->data.assignment.left, full_path, sizeof(full_path)) == 0) {
                const char *tail = strrchr(full_path, '/');
                tail = tail ? tail + 1 : full_path;
                if (stmt->data.assignment.right && mc_emit_expr(ctx, stmt->data.assignment.right) != 0) return -1;
                if (strcmp(full_path, "CPU/Flags/Value") == 0) {
                    return mc_emit_a64_insn(&ctx->code, A64_INSN_MSR_NZCV_X0);
                }
                if (strcmp(full_path, "CPU/Flags/Interrupt/Enable") == 0) {
                    int enabled = 0;
                    if (stmt->data.assignment.right &&
                        stmt->data.assignment.right->type == AST_LITERAL &&
                        !stmt->data.assignment.right->data.literal.is_float) {
                        enabled = (stmt->data.assignment.right->data.literal.value.int_value != 0);
                    }
                    return mc_emit_a64_insn(&ctx->code, enabled ? A64_INSN_DAIFCLR_IRQ : A64_INSN_DAIFSET_IRQ);
                }
                if (strstr(full_path, "CPU/Current/Control/") == full_path) {
                    return mc_emit_a64_sysreg_write(tail, ctx);
                }
            }

            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_ACCESS &&
                stmt->data.assignment.left->data.access.member &&
                strcmp(stmt->data.assignment.left->data.access.member, "[index]") == 0) {
                uint32_t width = mc_access_index_elem_size(ctx, stmt->data.assignment.left);
                if (mc_emit_expr(ctx, stmt->data.assignment.right) != 0) return -1;
                if (mc_emit_coerce_acc_to_type(ctx,
                                               mc_expr_scalar_class(ctx, stmt->data.assignment.right),
                                               mc_access_runtime_type_name(ctx, stmt->data.assignment.left)) != 0) return -1;
                if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
                if (mc_emit_indexed_address(ctx, stmt->data.assignment.left) != 0) return -1;
                if (mc_emit_a64_pop_reg(ctx, 1) != 0) return -1;
                return mc_emit_a64_memop_disp(ctx, 0, 1, 0, 0, width);
            }

            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_ACCESS) {
                McStructInfo *base_struct = NULL;
                McStructField *field = NULL;
                if (mc_emit_a64_struct_base(ctx, stmt->data.assignment.left->data.access.object,
                                            &base_struct) == 0 &&
                    base_struct && stmt->data.assignment.left->data.access.member) {
                    field = mc_find_struct_field(base_struct,
                                                 stmt->data.assignment.left->data.access.member);
                    if (field) {
                        int access_width = (int)mc_a64_field_access_width(field->size);
                        /* Materialise the field address FIRST and keep it on the
                         * stack: the right-hand side is arbitrary and may reuse
                         * X0.. and the stack.  A nested target (`p\rect\x`) needs
                         * the base object's address (including its own offset)
                         * before the final field offset is applied. */
                        if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
                        if (stmt->data.assignment.right &&
                            mc_emit_expr(ctx, stmt->data.assignment.right) != 0) return -1;
                        if (mc_emit_coerce_acc_to_type(ctx,
                                                       mc_expr_scalar_class(ctx, stmt->data.assignment.right),
                                                       field->type_name) != 0) return -1;
                        if (mc_emit_a64_move_reg(ctx, 1, 0) != 0) return -1;
                        if (mc_emit_a64_pop_reg(ctx, 0) != 0) return -1;
                        return mc_emit_a64_memop_disp(ctx, 0, 1, 0,
                                                      (int32_t)field->offset, access_width);
                    }
                }
                mc_error(ctx, stmt->data.assignment.left,
                         "Cannot resolve assignment target field '%s' (the base must be a "
                         "variable/pointer whose struct layout is known)",
                         stmt->data.assignment.left->data.access.member
                             ? stmt->data.assignment.left->data.access.member : "?");
                return -1;
            }

            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_IDENT) {
                const char *left_name = stmt->data.assignment.left->data.ident.name;
                McSymbol *sym;
                char reg_name[64];
                int reg_id;
                if (mc_emit_expr(ctx, stmt->data.assignment.right) != 0) return -1;
                if (!left_name) return 0;
                sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, left_name);
                {
                    McSymbol *tsym = sym ? sym : mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, left_name);
                    if (tsym && tsym->type_name &&
                        mc_emit_coerce_acc_to_type(ctx,
                                                   mc_expr_scalar_class(ctx, stmt->data.assignment.right),
                                                   tsym->type_name) != 0) return -1;
                }
                if (sym) {
                    if (sym->kind == MC_SYM_STACK) return mc_emit_store_acc_to_stack(ctx, sym->stack_offset);
                    if (sym->kind == MC_SYM_REG_ALIAS) return mc_emit_mov_reg_id_from_acc(ctx, sym->reg_id);
                }
                /* AArch64 global store: the value is already in x0.  Move it to
                 * the second argument register, materialise the truth/pulse
                 * address in x0, then store at the declared width.  This branch
                 * used to be absent, so `g/... = value` only evaluated the RHS
                 * and silently discarded it. */
                sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, left_name);
                if (sym && (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM)) {
                    uint32_t width = mc_type_size_from_name(ctx, sym->type_name);
                    int access_width;
                    if (width == 0 || width > 8) width = 8;
                    access_width = (width <= 4) ? 4 : 8;
                    if (mc_emit_a64_move_reg(ctx, 1, 0) != 0) return -1;
                    if (mc_emit_global_addr(ctx, sym, 0) != 0) return -1;
                    return mc_emit_a64_memop_disp(ctx, 0, 1, 0, 0, (uint32_t)access_width);
                }
                reg_id = mc_a64_reg_id_from_name(left_name);
                if (reg_id >= 0) return mc_emit_mov_reg_id_from_acc(ctx, reg_id);
                if (mc_parse_reg_pseudo_any(left_name, reg_name, sizeof(reg_name)) == 0) {
                    reg_id = mc_a64_reg_id_from_name(reg_name);
                    if (reg_id >= 0) return mc_emit_mov_reg_id_from_acc(ctx, reg_id);
                }
            }
            return mc_emit_expr(ctx, stmt->data.assignment.right);
        }
        case AST_BLOCK:
            for (i = 0; i < stmt->data.block.stmt_count; i++) {
                if (mc_emit_stmt(ctx, stmt->data.block.statements[i]) != 0) return -1;
            }
            return 0;
        case AST_IF_STMT:
            l_else = mc_new_label(ctx);
            l_end = mc_new_label(ctx);
            if (l_else < 0 || l_end < 0) return -1;
            if (mc_emit_condition(ctx, stmt->data.if_stmt.condition) != 0) return -1;
            if (mc_emit_jz_label(ctx, l_else) != 0) return -1;
            if (mc_emit_stmt(ctx, stmt->data.if_stmt.then_branch) != 0) return -1;
            if (mc_emit_jmp_label(ctx, l_end) != 0) return -1;
            if (mc_bind_label(ctx, l_else) != 0) return -1;
            if (stmt->data.if_stmt.else_branch && mc_emit_stmt(ctx, stmt->data.if_stmt.else_branch) != 0) return -1;
            return mc_bind_label(ctx, l_end);
        /* === 1. 重构 AArch64 WHILE 循环（加入嵌套安全 break_label 跟踪） === */
        case AST_WHILE_STMT: {
            int saved_break = ctx->break_label; /* 保存外层循环的目标 */
            int saved_continue = ctx->continue_label; /* SD-8: 保存外层的 continue 目标 */
            l_loop = mc_new_label(ctx);
            l_break = mc_new_label(ctx);
            if (l_loop < 0 || l_break < 0) return -1;
            
            ctx->break_label = l_break; /* 绑定本层循环的目标跳出点 */
            /* SD-8：`continue` 必须回到循环头（即重新求值条件），所以目标是 l_loop 本身。 */
            ctx->continue_label = l_loop;

            if (mc_bind_label(ctx, l_loop) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            if (mc_emit_condition(ctx, stmt->data.while_stmt.condition) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            if (mc_emit_jz_label(ctx, l_break) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            
            /* 编译循环体：此时内部若有 break/continue，将直接访问本层的 label */
            if (mc_emit_stmt(ctx, stmt->data.while_stmt.body) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            if (mc_emit_jmp_label(ctx, l_loop) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            
            int ret = mc_bind_label(ctx, l_break);
            ctx->break_label = saved_break; /* 恢复原有的外层循环退出点 */
            ctx->continue_label = saved_continue;
            return ret;
        }

        /* === 2. AArch64 BREAK / CONTINUE === */
        case AST_BREAK_STMT:
            if (ctx->break_label >= 0) {
                /* AArch64 模式下 mc_emit_jmp_label 会自动生成 b 指令并追加 Relocation */
                return mc_emit_jmp_label(ctx, ctx->break_label);
            }
            /* SD-8（不许静默）：循环外的 break 曾经静默 `return 0`，整条语句消失。 */
            mc_error(ctx, stmt, "'break' outside a loop (SD-8: an unimplementable control "
                                "transfer is a compile error, never a silent no-op)");
            return -1;
        case AST_CONTINUE_STMT:
            if (ctx->continue_label >= 0) {
                return mc_emit_jmp_label(ctx, ctx->continue_label);
            }
            mc_error(ctx, stmt, "'continue' outside a loop (SD-8)");
            return -1;
        case AST_HW_BLOCK: {
            int saved = ctx->in_hardware_block;
            ctx->in_hardware_block = 1;
            for (i = 0; i < stmt->data.hw_block.stmt_count; i++) {
                if (mc_emit_stmt(ctx, stmt->data.hw_block.statements[i]) != 0) {
                    ctx->in_hardware_block = saved;
                    return -1;
                }
            }
            ctx->in_hardware_block = saved;
            return 0;
        }
        case AST_SYS_BLOCK: {
            int saved_in_sys_block = ctx->in_sys_block;
            ctx->in_sys_block = 1;
            for (i = 0; i < stmt->data.sys_block.stmt_count; i++) {
                if (mc_emit_stmt(ctx, stmt->data.sys_block.statements[i]) != 0) {
                    ctx->in_sys_block = saved_in_sys_block;
                    return -1;
                }
            }
            ctx->in_sys_block = saved_in_sys_block;
            return 0;
        }
        case AST_HW_ISA_CALL:
            if (!ctx->in_hardware_block) {
                mc_error(ctx, stmt,
                         "'hardware\\isa\\...' is only valid inside a hardware { } block");
                return -1;
            }
            return mc_emit_hw_isa_param_call_a64(ctx,
                                                 stmt->data.hw_isa_call.isa_operation,
                                                 stmt->data.hw_isa_call.operands,
                                                 stmt->data.hw_isa_call.operand_count);
        case AST_HW_CONTROL_REG:
            if (!ctx->in_hardware_block || !stmt->data.hw_control_reg.reg_name) return -1;
            if (stmt->data.hw_control_reg.value) {
                if (mc_emit_expr(ctx, stmt->data.hw_control_reg.value) != 0) return -1;
                return mc_emit_a64_sysreg_write(stmt->data.hw_control_reg.reg_name, ctx);
            }
            return mc_emit_a64_sysreg_read(stmt->data.hw_control_reg.reg_name, ctx);
        case AST_HW_FLAG_ACCESS:
            if (!ctx->in_hardware_block) return -1;
            if (stmt->data.hw_flag_access.value) {
                if (stmt->data.hw_flag_access.value->type == AST_LITERAL &&
                    !stmt->data.hw_flag_access.value->data.literal.is_float) {
                    int enabled = stmt->data.hw_flag_access.value->data.literal.value.int_value != 0;
                    if (strcmp(stmt->data.hw_flag_access.flag_name, "Interrupt/Enable") == 0 ||
                        strcmp(stmt->data.hw_flag_access.flag_name, "IF") == 0) {
                        return mc_emit_a64_insn(&ctx->code, enabled ? A64_INSN_DAIFCLR_IRQ : A64_INSN_DAIFSET_IRQ);
                    }
                }
                if (mc_emit_expr(ctx, stmt->data.hw_flag_access.value) != 0) return -1;
                return mc_emit_a64_insn(&ctx->code, A64_INSN_MSR_NZCV_X0);
            }
            return mc_emit_a64_insn(&ctx->code, A64_INSN_MRS_NZCV_X0);
        case AST_SILICON_BLOCK:
            for (i = 0; i < stmt->data.silicon_block.stmt_count; i++) {
                ASTNode *sil = stmt->data.silicon_block.statements[i];
                if (!sil) continue;
                switch (sil->type) {
                    case AST_PIPELINE_BLOCK:
                        if (mc_emit_a64_insn(&ctx->code, A64_INSN_DSB_SY) != 0) return -1;
                        if (mc_emit_a64_insn(&ctx->code, A64_INSN_ISB) != 0) return -1;
                        break;
                    case AST_PIPELINE_BARRIER:
                        if (mc_emit_a64_insn(&ctx->code, A64_INSN_DMB_SY) != 0) return -1;
                        break;
                    case AST_CACHE_OPERATION:
                        if (sil->data.cache_operation.target && mc_emit_expr(ctx, sil->data.cache_operation.target) != 0) return -1;
                        if (mc_emit_a64_insn(&ctx->code, A64_INSN_DC_CIVAC_X0) != 0) return -1;
                        break;
                    case AST_PREFETCH_OPERATION:
                        if (sil->data.prefetch_operation.address && mc_emit_expr(ctx, sil->data.prefetch_operation.address) != 0) return -1;
                        if (mc_emit_a64_insn(&ctx->code, A64_INSN_PRFM_PLDL1KEEP_X0) != 0) return -1;
                        break;
                    default:
                        break;
                }
            }
            return 0;
        case AST_HW_MORPH_BLOCK:
            for (i = 0; i < stmt->data.hw_morph_block.stmt_count; i++) {
                if (mc_emit_stmt(ctx, stmt->data.hw_morph_block.statements[i]) != 0) return -1;
            }
            return 0;

        /* =====================================================================
         * SD-8（不许静默）：本后端**没有实现**的语句种类。
         *
         * 它们此前一律落进 `default: return 0` —— 编译成功、产物里整段语句消失。
         * AethelOS Stage-1 的 5 个 `continue` 正是这样变成空操作的。现在每一条
         * 都是**编译期硬报错**并点名可用的替代写法，绝不静默。
         * （`asm{}`/`bytes{}` 只有旧文本汇编路径发射；本后端不产生它们。）
         * ===================================================================== */
        case AST_FOR_STMT:
            return mc_emit_for_stmt(ctx, stmt);
        case AST_SWITCH_STMT:
        case AST_SWITCH_CASE:
            mc_error(ctx, stmt, "'switch' is not implemented by this backend (SD-8: the "
                                "whole switch would be silently dropped); use `if`/`while`");
            return -1;
        case AST_MATCH_STMT:
            return mc_emit_match_stmt(ctx, stmt);
        case AST_GUARD_STMT:
            mc_error(ctx, stmt, "'guard' is not implemented by this backend (SD-8: the "
                                "guard and its else-branch would be silently dropped)");
            return -1;
        case AST_DEFER_STMT:
            mc_error(ctx, stmt, "'defer' is not implemented by this backend (SD-8: the "
                                "deferred block would never run)");
            return -1;
        case AST_ASM_BLOCK:
            mc_error(ctx, stmt, "inline `asm{...}` blocks are not emitted by this backend "
                                "(SD-8: the block would be silently dropped)");
            return -1;
        case AST_BYTES_BLOCK:
            mc_error(ctx, stmt, "inline `bytes{...}` blocks are not emitted by this backend "
                                "(SD-8: the bytes would be silently dropped)");
            return -1;
        case AST_PBIT_DECL:
            mc_error(ctx, stmt, "`pbit` bit-field declarations are not emitted for this "
                                "target (SD-8: they would be silently dropped)");
            return -1;
        case AST_METAL_BLOCK:
            mc_error(ctx, stmt, "`metal{...}` blocks are not emitted for this target (SD-8)");
            return -1;
        case AST_WIN_BLOCK:
            mc_error(ctx, stmt, "`win{...}` blocks are not emitted for this target (SD-8)");
            return -1;

        default:
            return 0;
    }
}

/* ============================================================================
 * E-0.1 / E-0.2 -- the ICC call form.
 *
 * A named EightCC intent call (`Hdw/PioB(0x60)`, `Mem/PrjW(va, ctrl)`) compiles
 * to exactly:
 *
 *     RDI/RSI/RDX <- arg1/arg2/arg3   (a missing argument is zeroed, never left
 *                                      as the caller's garbage -- docs/ICC.md §2)
 *     RAX         <- the EightCC immediate (little-endian ASCII fold)
 *     0F 05 90 90 90 90               <- the fixed 6-byte ICC slot (D-32)
 *
 * and the value of the call expression is RAX (the status word / entity product).
 *
 * IRON RULE (E-0.1): the literal `hardware\isa\syscall()` intrinsic is NOT this
 * form and keeps emitting its historical 2 bytes (0F 05).  Only this named form
 * emits the 6-byte slot, so pre-existing images that hand-rolled the gate are
 * byte-identical to before.
 *
 * Conflict resolution (documented in docs/E0-COMPILER.md §E-0.2): a user-defined
 * function of the same name wins; when BOTH a user definition and a dictionary
 * intent exist the call is ambiguous and is a hard error asking for an explicit
 * choice.  `tests/corpus/negative/e0_icc_ambiguous*.ae` locks this in.
 * ============================================================================ */

/* The fixed 6-byte ICC slot retains SYSCALL. ICCFSH uses a distinct four-byte NOP
 * marker after the instruction so an ordinary EightCC call with a coincidentally
 * matching R9 payload cannot enter the fast path. */
static int mc_emit_icc_slot(McCtx *ctx, int is_fsh) {
    if (!ctx) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
    if (is_fsh) {
        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x1F) != 0 ||
            mc_emit_u8(&ctx->code, 0x40) != 0 || mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
    } else {
        for (int i = 0; i < 4; i++) {
            if (mc_emit_u8(&ctx->code, 0x90) != 0) return -1;
        }
    }
    return 0;
}

/* Zero RDI / RSI / RDX, which is the frozen "no operand" encoding (docs/ICC.md §2:
 * `RDI` op1, `RSI` slice control word, `RDX` op2; a call with no span passes 0). */
static int mc_emit_icc_zero_argreg(McCtx *ctx, int arg_idx) {
    if (!ctx || !mc_is_x64(ctx)) return -1;
    switch (arg_idx) {
        case 0: return (mc_emit_u8(&ctx->code, 0x31) || mc_emit_u8(&ctx->code, 0xFF)) ? -1 : 0; /* xor edi,edi */
        case 1: return (mc_emit_u8(&ctx->code, 0x31) || mc_emit_u8(&ctx->code, 0xF6)) ? -1 : 0; /* xor esi,esi */
        case 2: return (mc_emit_u8(&ctx->code, 0x31) || mc_emit_u8(&ctx->code, 0xD2)) ? -1 : 0; /* xor edx,edx */
        default: return -1;
    }
}

/* Returns 1 when the callee was recognised as an ICC intent (emitted), 0 when the
 * callee is not an ICC intent at all, -1 on a hard error (message already set). */
static int mc_try_emit_icc_call(McCtx *ctx, ASTNode *call_expr) {
    const AbiEightCC *intent;
    const char *name;
    const char *intent_name;
    uint64_t func_off = 0;
    int i;
    int nargs;
    int is_fsh;

    if (!ctx || !call_expr || call_expr->type != AST_CALL) return 0;
    if (!mc_is_x64(ctx)) return 0;   /* handled (and rejected) on the AArch64 path */
    if (!call_expr->data.call.func || call_expr->data.call.func->type != AST_IDENT) return 0;
    name = call_expr->data.call.func->data.ident.name;
    if (!name) return 0;

    is_fsh = strncmp(name, "Fsh/", 4) == 0;
    intent_name = is_fsh ? name + 4 : name;
    intent = abi_eightcc_lookup(intent_name);
    if (!intent) {
        if (is_fsh) {
            mc_error(ctx, call_expr, "Unknown ICCFSH EightCC intent '%s'", intent_name);
            return -1;
        }
        return 0;
    }

    if (mc_ctx_find_func(ctx, intent_name, &func_off) == 0) {
        mc_error(ctx, call_expr,
                 "Ambiguous call to '%s': it names both a user-defined function and ICC "
                 "intent #%u (immediate 0x%016llX). Rename the function or call the ICC "
                 "intent through a distinct spelling; the compiler will not guess.",
                 intent_name, intent->index, (unsigned long long)intent->immediate);
        return -1;
    }

    nargs = call_expr->data.call.arg_count;
    if (nargs < 0) return -1;
    if (nargs > 3) {
        /* Conservative reading registered in docs/EMIT-PLACEHOLDERS.md: the frozen
         * matrix carries exactly three input operands (RDI/RSI/RDX) beyond the
         * intent itself, so a fourth argument has no defined home.  Refuse rather
         * than invent a register. */
        mc_error(ctx, call_expr,
                 "ICC intent '%s' called with %d arguments, but the frozen four-register "
                 "matrix (docs/ICC.md §2) carries at most 3 (RDI, RSI, RDX)",
                 name, nargs);
        return -1;
    }

    /* =====================================================================
     * **调用者现场保护（本轮修复：ICC 内联调用的寄存器闭包）**
     *
     * ICC 调用是**内联**的 `syscall`（`0F 05`），不是一次 C 调用。寄存器
     * 分配器并不知道这里有一个调用点，因此完全可能在 R9/R10/RCX/R11/RDI/RSI
     * 里保留跨调用活跃的局部量/返回值。而这条路径实际会改写它们：
     *   · `syscall` 指令本身：RCX <- 返回 RIP、R11 <- RFLAGS（架构规定）；
     *   · LSTAR stub：R10 <- 本核 PerCpu 块地址（已单独保护过）；
     *   · 内核 `syscall/entry` 是普通函数：按 SysV 可以自由使用
     *     R9/RDI/RSI/RCX/R11 作临时寄存器（RAX/RDX/R8 是 ICC 的产物，
     *     所以那三个按约定就是"输出"，调用方不得跨调用依赖）。
     *
     * 只保护 R10 时，实测会出现"局部量/返回值被折叠成栈地址"：
     *   `Vfs/AttP` 的返回值 0x100a203f88（Broker 栈）、Broker 的
     *   `g/brk/alias` 解析到 Context 页、VFS/Aura 在随机函数里用野生指针
     *   #PF。这些都不是逻辑错，而是内联 syscall 把活跃寄存器踩了。
     *
     * 保护必须在**参数求值之前**压栈：求值本身就可能改写 RDI/RSI（它们
     * 是调用者现场的一部分）；而参数随后压栈、再按 RDI/RSI/RDX 弹出，
     * 保存区在参数区之下，顺序天然是 LIFO。
     * ===================================================================== */
    /* Callee-saved set the kernel entry may use: `syscall/entry` is a normal
     * function whose prologue pushes RBX/RBP/R12-R15 and whose epilogue is
     * NEVER EXECUTED (it leaves through `sysretq` from the middle of the body).
     * Those registers are therefore *not* restored on the ICC return path: any
     * local the entry (or its callees' caller-saved usage) put in them leaks
     * into the user's RBX/RBP/R12..R15.  Since the allocator keeps live user
     * values in callee-saved registers across the inline ICC call, this is a
     * direct corruption path (observed: Aura's window index / iface pointer
     * turning into wild values, Broker writing to its read-only Context page).
     *
     * Save the COMPLETE non-output set here:
     *   outputs (frozen ICC ABI): RAX = status, RDX = entity, R8 = aux
     *     -> never saved, they are the call's products;
     *   preserved: RBX, RBP, RCX, R11, R9, R10, RDI, RSI, R12, R13, R14, R15.
     * The save happens BEFORE argument evaluation (evaluation itself may use
     * RDI/RSI/etc.); arguments are then pushed on top and popped into
     * RDI/RSI/RDX, so the restore below is plain LIFO. */
    /* push rbx */
    if (mc_emit_u8(&ctx->code, 0x53) != 0) return -1;
    /* push rbp */
    if (mc_emit_u8(&ctx->code, 0x55) != 0) return -1;
    /* push rcx */
    if (mc_emit_u8(&ctx->code, 0x51) != 0) return -1;
    /* push r11 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x53) != 0) return -1;
    /* push r9 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x51) != 0) return -1;
    /* push r10 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x52) != 0) return -1;
    /* push rdi */
    if (mc_emit_u8(&ctx->code, 0x57) != 0) return -1;
    /* push rsi */
    if (mc_emit_u8(&ctx->code, 0x56) != 0) return -1;
    /* push r12 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x54) != 0) return -1;
    /* push r13 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x55) != 0) return -1;
    /* push r14 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x56) != 0) return -1;
    /* push r15 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x57) != 0) return -1;

    for (i = nargs - 1; i >= 0; i--) {
        if (!call_expr->data.call.args || !call_expr->data.call.args[i]) return -1;
        if (mc_emit_expr(ctx, call_expr->data.call.args[i]) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;   /* push rax */
    }
    for (i = 0; i < 3; i++) {
        if (i < nargs) {
            if (mc_emit_pop_argreg(ctx, i) != 0) return -1; /* RDI, RSI, RDX */
        } else {
            if (mc_emit_icc_zero_argreg(ctx, i) != 0) return -1;
        }
    }

    /* RAX <- the EightCC immediate (mov rax, imm64). */
    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xB8) != 0) return -1;
    if (mc_emit_u64(&ctx->code, intent->immediate) != 0) return -1;

    if (is_fsh) {
        /* The FSH cookie rides in R9; the caller's R9 is already saved above. */
        if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0xB9) != 0) return -1;
        if (mc_emit_u64(&ctx->code, UINT64_C(0x0031485346434349)) != 0) return -1;
    }
    if (mc_emit_icc_slot(ctx, is_fsh) != 0) return -1;
    /* LIFO restore of the saved set. RAX/RDX/R8 intentionally keep the ICC
     * products (status / entity / auxiliary); every other register returns to
     * the exact pre-call value. */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x5F) != 0) return -1; /* pop r15 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x5E) != 0) return -1; /* pop r14 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x5D) != 0) return -1; /* pop r13 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x5C) != 0) return -1; /* pop r12 */
    if (mc_emit_u8(&ctx->code, 0x5E) != 0) return -1;                     /* pop rsi */
    if (mc_emit_u8(&ctx->code, 0x5F) != 0) return -1;                     /* pop rdi */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x5A) != 0) return -1; /* pop r10 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x59) != 0) return -1; /* pop r9 */
    if (mc_emit_u8(&ctx->code, 0x41) != 0 || mc_emit_u8(&ctx->code, 0x5B) != 0) return -1; /* pop r11 */
    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;                     /* pop rcx */
    if (mc_emit_u8(&ctx->code, 0x5D) != 0) return -1;                     /* pop rbp */
    if (mc_emit_u8(&ctx->code, 0x5B) != 0) return -1;                     /* pop rbx */
    return 1;
}

/* ============================================================================
 * SIMD intrinsic emission (`vintrin<op, T, N>`), x86-64 only.
 *
 * WHY THIS SHAPE.  `vector<T,N>` is the language's vector type; N is the
 * TOTAL SIZE IN BYTES (16, 32 or 64), exactly as the Hardware Layer manual
 * describes (`vector<UInt8,32>` == YMM).  A vector value lives in an ordinary
 * stack slot (or a global), so it needs no allocator: every intrinsic loads its
 * operands into the architectural scratch vectors, emits ONE well-known
 * AVX2/AVX-512 instruction, and stores the result back.  Nothing here touches
 * scalar code generation: a source with no `vintrin<...>` call emits exactly
 * the same bytes as before.
 *
 * Scratch contract (documented, asserted): xmm/ymm/zmm 0..2 are temporaries and
 * xmm3 holds a scalar broadcast/shift count.  A function that binds physical
 * vector registers must not use those four at the same time.
 * ========================================================================= */

typedef struct {
    char op[32];
    char lane_type[32];
    int nbytes;                 /* 16 / 32 / 64 */
    int width;                  /* 128 / 256 / 512 */
    int lanes;                  /* nbytes / 4 */
    int is_signed;              /* Int32 */
} McSimdSpec;

static int mc_simd_split3(const char *inner, char out[3][64]) {
    const char *p = inner;
    int f;
    for (f = 0; f < 3; f++) {
        size_t used = 0;
        while (*p == ' ' || *p == '\t') p++;
        while (*p && *p != ',' && used + 1 < 64) out[f][used++] = *p++;
        out[f][used] = '\0';
        while (used > 0 && (out[f][used - 1] == ' ' || out[f][used - 1] == '\t')) {
            out[f][--used] = '\0';
        }
        if (f < 2) {
            if (*p != ',') return -1;
            p++;
        }
    }
    while (*p == ' ' || *p == '\t') p++;
    return *p == '\0' ? 0 : -1;
}

static int mc_simd_parse_spec(McCtx *ctx, ASTNode *call, McSimdSpec *spec) {
    const char *name;
    const char *lt;
    const char *gt;
    char inner[160];
    char f[3][64];
    char *endp = NULL;
    unsigned long n;
    size_t len;

    if (!ctx || !call || !spec || call->type != AST_CALL || !call->data.call.func ||
        call->data.call.func->type != AST_IDENT || !call->data.call.func->data.ident.name) {
        return -1;
    }
    name = call->data.call.func->data.ident.name;
    if (strncmp(name, "vintrin<", 8) != 0) return -1;
    lt = name + 7;                       /* points at '<' */
    gt = strrchr(name, '>');
    if (!gt || gt <= lt + 1) {
        mc_error(ctx, call, "malformed SIMD intrinsic '%s': expected vintrin<op, T, N>", name);
        return -1;
    }
    len = (size_t)(gt - lt - 1);
    if (len >= sizeof(inner)) {
        mc_error(ctx, call, "SIMD intrinsic name is too long");
        return -1;
    }
    memcpy(inner, lt + 1, len);
    inner[len] = '\0';
    memset(spec, 0, sizeof(*spec));
    if (mc_simd_split3(inner, f) != 0) {
        mc_error(ctx, call, "malformed SIMD intrinsic '%s': expected exactly op, T, N", name);
        return -1;
    }
    snprintf(spec->op, sizeof(spec->op), "%s", f[0]);
    snprintf(spec->lane_type, sizeof(spec->lane_type), "%s", f[1]);
    if (strcmp(spec->lane_type, "UInt32") == 0 || strcmp(spec->lane_type, "u32") == 0) {
        spec->is_signed = 0;
    } else if (strcmp(spec->lane_type, "Int32") == 0 || strcmp(spec->lane_type, "i32") == 0) {
        spec->is_signed = 1;
    } else {
        mc_error(ctx, call,
                 "SIMD lane type '%s' is not supported: only UInt32/Int32 (32-bit lanes) "
                 "are defined by the current AVX2/AVX-512 emitter",
                 spec->lane_type);
        return -1;
    }
    n = strtoul(f[2], &endp, 0);
    if (!f[2][0] || !endp || *endp != '\0' || (n != 16 && n != 32 && n != 64)) {
        mc_error(ctx, call,
                 "SIMD width N='%s' is not supported: N is the total byte size and must "
                 "be 16 (XMM), 32 (YMM) or 64 (ZMM)",
                 f[2]);
        return -1;
    }
    spec->nbytes = (int)n;
    spec->width = (int)n * 8;
    spec->lanes = (int)n / 4;
    return 0;
}

/* Resolve a vector operand and prove its declared type matches the intrinsic. */
static McSymbol *mc_simd_find_vec(McCtx *ctx, ASTNode *expr, const McSimdSpec *spec,
                                  const char *role) {
    McSymbol *sym;
    const char *t;
    const char *comma;
    const char *gt;
    char elem[64];
    size_t elen;
    int nbytes;

    if (!expr || expr->type != AST_IDENT || !expr->data.ident.name) {
        mc_error(ctx, expr, "SIMD %s operand must be a named vector<T,N> variable", role);
        return NULL;
    }
    sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, expr->data.ident.name);
    if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, expr->data.ident.name);
    if (!sym || !sym->type_name) {
        mc_error(ctx, expr, "SIMD %s operand '%s' is not a declared vector<T,N> variable",
                 role, expr->data.ident.name);
        return NULL;
    }
    t = mc_trim_type_prefixes(sym->type_name);
    if (strncmp(t, "vector<", 7) != 0) {
        mc_error(ctx, expr,
                 "SIMD %s operand '%s' has type '%s'; a stack/global vector<T,N> value is "
                 "required (physical reg<...> aliases are not part of this intrinsic ABI)",
                 role, expr->data.ident.name, t);
        return NULL;
    }
    comma = strchr(t + 7, ',');
    gt = strrchr(t, '>');
    if (!comma || !gt || comma >= gt) {
        mc_error(ctx, expr, "SIMD %s operand '%s' has malformed vector type '%s'",
                 role, expr->data.ident.name, t);
        return NULL;
    }
    elen = (size_t)(comma - (t + 7));
    if (elen == 0 || elen >= sizeof(elem)) {
        mc_error(ctx, expr, "SIMD %s operand '%s' has malformed vector element type",
                 role, expr->data.ident.name);
        return NULL;
    }
    memcpy(elem, t + 7, elen);
    elem[elen] = '\0';
    nbytes = atoi(comma + 1);
    {
        int elem_signed;
        if (strcmp(elem, "UInt32") == 0 || strcmp(elem, "u32") == 0) {
            elem_signed = 0;
        } else if (strcmp(elem, "Int32") == 0 || strcmp(elem, "i32") == 0) {
            elem_signed = 1;
        } else {
            mc_error(ctx, expr,
                     "SIMD %s operand '%s' declares lanes '%s'; only UInt32/Int32 "
                     "vectors are accepted", role, expr->data.ident.name, elem);
            return NULL;
        }
        if (elem_signed != spec->is_signed) {
            mc_error(ctx, expr,
                     "SIMD %s operand '%s' declares lanes '%s' but the intrinsic uses '%s'",
                     role, expr->data.ident.name, elem, spec->lane_type);
            return NULL;
        }
    }
    if (nbytes != spec->nbytes) {
        mc_error(ctx, expr,
                 "SIMD %s operand '%s' is vector<%s,%d> (%d bytes) but the intrinsic "
                 "selects %d bytes",
                 role, expr->data.ident.name, elem, nbytes, nbytes, spec->nbytes);
        return NULL;
    }
    if (sym->kind != MC_SYM_STACK && sym->kind != MC_SYM_GLOBAL &&
        sym->kind != MC_SYM_PULSE_MEM) {
        mc_error(ctx, expr, "SIMD %s operand '%s' has unsupported storage", role,
                 expr->data.ident.name);
        return NULL;
    }
    return sym;
}

/* One VEX (128/256) or EVEX (512) instruction.  `rm_is_reg` selects ModRM mod=11;
 * otherwise the operand is [rax] (the caller has already materialised it). */
static int mc_simd_emit(McCtx *ctx, int width, int map, int pp, int opcode,
                        int reg, int vvvv, int rm, int rm_is_reg,
                        int imm, int has_imm) {
    uint8_t modrm;
    if (!ctx || !mc_is_x64(ctx)) return -1;
    if (width != 128 && width != 256 && width != 512) return -1;
    if (reg < 0 || reg > 15 || vvvv < 0 || vvvv > 15) return -1;
    if (rm_is_reg && (rm < 0 || rm > 15)) return -1;
    if (width == 512) {
        uint8_t p0 = (uint8_t)(((~(reg >> 4)) & 1) << 7);
        uint8_t p1;
        uint8_t p2;
        p0 |= 0x40;                                    /* X' = 1, X = 0 */
        /* EVEX B' extends the ModRM.rm/base register.  For [rax] the base is 0,
         * so the inverted bit is 1; leaving it 0 silently turns [rax] into [r8]. */
        p0 |= (uint8_t)(((~(rm_is_reg ? (rm >> 4) : 0)) & 1) << 5);   /* B' */
        p0 |= (uint8_t)(((~(reg >> 3)) & 1) << 4);     /* R */
        p0 |= (uint8_t)(map & 3);
        p1 = (uint8_t)(((~vvvv) & 0xF) << 3);
        p1 |= 0x04;                                    /* EVEX fixed 1 */
        p1 |= (uint8_t)(pp & 3);
        p2 = 0x40;                                     /* z=0, L'L=10 (512), b=0 */
        p2 |= (uint8_t)(((~(vvvv >> 4)) & 1) << 3);    /* V' */
        if (mc_emit_u8(&ctx->code, 0x62) != 0 ||
            mc_emit_u8(&ctx->code, p0) != 0 ||
            mc_emit_u8(&ctx->code, p1) != 0 ||
            mc_emit_u8(&ctx->code, p2) != 0) return -1;
    } else {
        int R = (reg >> 3) & 1;
        int B = rm_is_reg ? ((rm >> 3) & 1) : 0;
        int L = (width == 256) ? 1 : 0;
        if (map == 1 && !B) {
            uint8_t b1 = (uint8_t)(((~R) & 1) << 7);
            b1 |= (uint8_t)(((~vvvv) & 0xF) << 3);
            b1 |= (uint8_t)(L << 2);
            b1 |= (uint8_t)(pp & 3);
            if (mc_emit_u8(&ctx->code, 0xC5) != 0 ||
                mc_emit_u8(&ctx->code, b1) != 0) return -1;
        } else {
            uint8_t b1 = (uint8_t)(((~R) & 1) << 7);
            uint8_t b2 = (uint8_t)(((~vvvv) & 0xF) << 3);
            b1 |= 0x40;                                /* X = 0 -> X' = 1 */
            b1 |= (uint8_t)(((~B) & 1) << 5);
            b1 |= (uint8_t)(map & 3);
            b2 |= (uint8_t)(L << 2);
            b2 |= (uint8_t)(pp & 3);
            if (mc_emit_u8(&ctx->code, 0xC4) != 0 ||
                mc_emit_u8(&ctx->code, b1) != 0 ||
                mc_emit_u8(&ctx->code, b2) != 0) return -1;
        }
    }
    if (mc_emit_u8(&ctx->code, (uint8_t)opcode) != 0) return -1;
    modrm = (uint8_t)((reg & 7) << 3);
    modrm |= rm_is_reg ? (uint8_t)(0xC0 | (rm & 7)) : 0x00;
    if (mc_emit_u8(&ctx->code, modrm) != 0) return -1;
    if (has_imm && mc_emit_u8(&ctx->code, (uint8_t)imm) != 0) return -1;
    return 0;
}

static int mc_simd_vec_load(McCtx *ctx, const McSimdSpec *spec, McSymbol *sym,
                            int reg, int aligned) {
    if (mc_symbol_base_addr_to_rax(ctx, sym) != 0) return -1;
    return mc_simd_emit(ctx, spec->width, 1, aligned ? 1 : 2, 0x6F,
                        reg, 0, 0, 0, 0, 0);
}

static int mc_simd_vec_store(McCtx *ctx, const McSimdSpec *spec, McSymbol *sym,
                             int reg, int aligned) {
    if (mc_symbol_base_addr_to_rax(ctx, sym) != 0) return -1;
    return mc_simd_emit(ctx, spec->width, 1, aligned ? 1 : 2, 0x7F,
                        reg, 0, 0, 0, 0, 0);
}

static int mc_simd_rrr(McCtx *ctx, const McSimdSpec *spec, int map, int pp, int opcode,
                       int dst, int a, int b, int imm, int has_imm) {
    return mc_simd_emit(ctx, spec->width, map, pp, opcode, dst, a, b, 1, imm, has_imm);
}

static int mc_simd_shift_imm(McCtx *ctx, const McSimdSpec *spec, int ext,
                             int dst, int src, int imm) {
    /* 72 /ext ib: ModRM.reg is the opcode extension; VEX.vvvv is the destination.
     * All three shift groups use the 66 (pp=1) form. */
    return mc_simd_emit(ctx, spec->width, 1, 1, 0x72, ext, dst, src, 1, imm, 1);
}

static int mc_simd_shift_var(McCtx *ctx, const McSimdSpec *spec, int opcode,
                             int dst, int src, ASTNode *count) {
    /* vpslld/vpsrld/vpsrad dst, src, xmm3; xmm3 = count (low dword). */
    if (mc_emit_expr(ctx, count) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xC5) != 0 ||
        mc_emit_u8(&ctx->code, 0xF9) != 0 ||
        mc_emit_u8(&ctx->code, 0x6E) != 0 ||
        mc_emit_u8(&ctx->code, 0xD8) != 0) return -1;   /* vmovd xmm3, eax */
    return mc_simd_emit(ctx, spec->width, 1, 1, opcode, dst, src, 3, 1, 0, 0);
}

/* vpandn d, s1, s2  ==  ~s1 & s2 (AVX2/AVX-512, 32-bit lanes). */
static int mc_simd_gt_u32(McCtx *ctx, const McSimdSpec *spec,
                          int dst, int a, int b) {
    /* ge = (max_u(a,b) == a); gt = ge & ~(a == b). */
    if (mc_simd_rrr(ctx, spec, 2, 1, 0x3F, dst, a, b, 0, 0) != 0) return -1;
    if (mc_simd_rrr(ctx, spec, 1, 1, 0x76, dst, dst, a, 0, 0) != 0) return -1;
    if (mc_simd_rrr(ctx, spec, 1, 1, 0x76, a, a, b, 0, 0) != 0) return -1;
    if (mc_simd_rrr(ctx, spec, 1, 1, 0xDF, dst, a, dst, 0, 0) != 0) return -1;
    return 0;
}

static int mc_emit_simd_intrinsic(McCtx *ctx, ASTNode *call) {
    McSimdSpec spec;
    McSymbol *dst = NULL;
    McSymbol *a = NULL;
    McSymbol *b = NULL;
    int ac;
    int s0 = 0, s1 = 1, s2 = 2;
    const char *op;

    if (!ctx || !call || call->type != AST_CALL) return -1;
    if (!mc_is_x64(ctx)) {
        mc_error(ctx, call, "SIMD intrinsics are only emitted for the x86-64 AVX2/AVX-512 "
                            "backend; this compilation targets a different ISA");
        return -1;
    }
    if (mc_simd_parse_spec(ctx, call, &spec) != 0) return -1;
    ac = call->data.call.arg_count;
    op = spec.op;

    /* ---- memory movement ------------------------------------------------ */
    if (strcmp(op, "load") == 0 || strcmp(op, "loadu") == 0 || strcmp(op, "loada") == 0) {
        if (ac != 2) {
            mc_error(ctx, call, "vintrin<%s,...> takes (dst_vector, source_address)", op);
            return -1;
        }
        dst = mc_simd_find_vec(ctx, call->data.call.args[0], &spec, "destination");
        if (!dst) return -1;
        if (mc_emit_expr(ctx, call->data.call.args[1]) != 0) return -1;  /* RAX = addr */
        if (mc_simd_emit(ctx, spec.width, 1, strcmp(op, "loada") == 0 ? 1 : 2, 0x6F,
                         s0, 0, 0, 0, 0, 0) != 0) return -1;
        if (mc_simd_vec_store(ctx, &spec, dst, s0, 0) != 0) return -1;
        return mc_emit_mov_acc_imm(ctx, 0);
    }
    if (strcmp(op, "store") == 0 || strcmp(op, "storeu") == 0 || strcmp(op, "storea") == 0) {
        if (ac != 2) {
            mc_error(ctx, call, "vintrin<%s,...> takes (destination_address, source_vector)", op);
            return -1;
        }
        a = mc_simd_find_vec(ctx, call->data.call.args[1], &spec, "source");
        if (!a) return -1;
        if (mc_simd_vec_load(ctx, &spec, a, s0, 0) != 0) return -1;
        if (mc_emit_expr(ctx, call->data.call.args[0]) != 0) return -1;  /* RAX = addr */
        if (mc_simd_emit(ctx, spec.width, 1, strcmp(op, "storea") == 0 ? 1 : 2, 0x7F,
                         s0, 0, 0, 0, 0, 0) != 0) return -1;
        return mc_emit_mov_acc_imm(ctx, 0);
    }
    if (strcmp(op, "broadcast") == 0 || strcmp(op, "bcast") == 0) {
        if (ac != 2) {
            mc_error(ctx, call, "vintrin<%s,...> takes (dst_vector, scalar32)", op);
            return -1;
        }
        dst = mc_simd_find_vec(ctx, call->data.call.args[0], &spec, "destination");
        if (!dst) return -1;
        if (mc_emit_expr(ctx, call->data.call.args[1]) != 0) return -1;  /* eax = scalar */
        if (mc_emit_u8(&ctx->code, 0xC5) != 0 ||
            mc_emit_u8(&ctx->code, 0xF9) != 0 ||
            mc_emit_u8(&ctx->code, 0x6E) != 0 ||
            mc_emit_u8(&ctx->code, 0xD8) != 0) return -1;   /* vmovd xmm3, eax */
        if (mc_simd_emit(ctx, spec.width, 2, 1, 0x58, s0, 0, 3, 1, 0, 0) != 0) return -1;
        if (mc_simd_vec_store(ctx, &spec, dst, s0, 0) != 0) return -1;
        return mc_emit_mov_acc_imm(ctx, 0);
    }
    if (strcmp(op, "broadcastm") == 0 || strcmp(op, "bcastm") == 0) {
        if (ac != 2) {
            mc_error(ctx, call, "vintrin<%s,...> takes (dst_vector, scalar_address)", op);
            return -1;
        }
        dst = mc_simd_find_vec(ctx, call->data.call.args[0], &spec, "destination");
        if (!dst) return -1;
        if (mc_emit_expr(ctx, call->data.call.args[1]) != 0) return -1;  /* RAX = addr */
        if (mc_simd_emit(ctx, spec.width, 2, 1, 0x58, s0, 0, 0, 0, 0, 0) != 0) return -1;
        if (mc_simd_vec_store(ctx, &spec, dst, s0, 0) != 0) return -1;
        return mc_emit_mov_acc_imm(ctx, 0);
    }

    /* ---- one-source operations ----------------------------------------- */
    if (strcmp(op, "not") == 0) {
        if (ac != 2) {
            mc_error(ctx, call, "vintrin<not,...> takes (dst_vector, src_vector)");
            return -1;
        }
        dst = mc_simd_find_vec(ctx, call->data.call.args[0], &spec, "destination");
        a = mc_simd_find_vec(ctx, call->data.call.args[1], &spec, "source");
        if (!dst || !a) return -1;
        if (mc_simd_vec_load(ctx, &spec, a, s0, 0) != 0) return -1;
        if (spec.width == 512) {
            /* EVEX.VPTERNLOGD's destination is also its first source: A=B=C=s0
             * with imm8=0x55 is the NOT truth table.  Writing to a different
             * register would consume that register's stale value. */
            if (mc_simd_rrr(ctx, &spec, 3, 1, 0x25, s0, s0, s0, 0x55, 1) != 0) return -1;
        } else {
            if (mc_simd_rrr(ctx, &spec, 1, 1, 0x76, s1, s0, s0, 0, 0) != 0) return -1; /* all ones */
            if (mc_simd_rrr(ctx, &spec, 1, 1, 0xEF, s0, s1, s0, 0, 0) != 0) return -1; /* ~src */
        }
        if (mc_simd_vec_store(ctx, &spec, dst, s0, 0) != 0) return -1;
        return mc_emit_mov_acc_imm(ctx, 0);
    }

    /* ---- shifts --------------------------------------------------------- */
    if (strcmp(op, "shl") == 0 || strcmp(op, "shr") == 0 || strcmp(op, "sar") == 0) {
        int ext = (strcmp(op, "shl") == 0) ? 6 : (strcmp(op, "shr") == 0 ? 2 : 4);
        int imm;
        if (ac != 3) {
            mc_error(ctx, call, "vintrin<%s,...> takes (dst_vector, src_vector, imm8)", op);
            return -1;
        }
        if (strcmp(op, "sar") == 0 && !spec.is_signed) {
            mc_error(ctx, call, "vintrin<sar,...> requires Int32 lanes (UInt32 has no "
                                "arithmetic shift); use 'shr' for UInt32");
            return -1;
        }
        dst = mc_simd_find_vec(ctx, call->data.call.args[0], &spec, "destination");
        a = mc_simd_find_vec(ctx, call->data.call.args[1], &spec, "source");
        if (!dst || !a) return -1;
        if (!call->data.call.args[2] || call->data.call.args[2]->type != AST_LITERAL ||
            call->data.call.args[2]->data.literal.is_float) {
            mc_error(ctx, call, "vintrin<%s,...> needs a literal shift count in [0,255]", op);
            return -1;
        }
        imm = (int)(call->data.call.args[2]->data.literal.value.int_value);
        if (imm < 0 || imm > 31) {
            /* x86 masks a 32-bit lane shift count to 5 bits; accepting 32..255
             * would compile `shl x, 32` as a no-op without saying so. */
            mc_error(ctx, call, "SIMD shift count %d is out of range: 32-bit lanes "
                                "accept 0..31", imm);
            return -1;
        }
        if (mc_simd_vec_load(ctx, &spec, a, s0, 0) != 0) return -1;
        if (mc_simd_shift_imm(ctx, &spec, ext, s1, s0, imm) != 0) return -1;
        if (mc_simd_vec_store(ctx, &spec, dst, s1, 0) != 0) return -1;
        return mc_emit_mov_acc_imm(ctx, 0);
    }
    if (strcmp(op, "shlv") == 0 || strcmp(op, "shrv") == 0 || strcmp(op, "sarv") == 0) {
        int opcode = (strcmp(op, "shlv") == 0) ? 0xF2 : (strcmp(op, "shrv") == 0 ? 0xD2 : 0xE2);
        if (ac != 3) {
            mc_error(ctx, call, "vintrin<%s,...> takes (dst_vector, src_vector, count)", op);
            return -1;
        }
        if (strcmp(op, "sarv") == 0 && !spec.is_signed) {
            mc_error(ctx, call, "vintrin<sarv,...> requires Int32 lanes");
            return -1;
        }
        dst = mc_simd_find_vec(ctx, call->data.call.args[0], &spec, "destination");
        a = mc_simd_find_vec(ctx, call->data.call.args[1], &spec, "source");
        if (!dst || !a) return -1;
        if (mc_simd_vec_load(ctx, &spec, a, s0, 0) != 0) return -1;
        if (mc_simd_shift_var(ctx, &spec, opcode, s1, s0, call->data.call.args[2]) != 0) return -1;
        if (mc_simd_vec_store(ctx, &spec, dst, s1, 0) != 0) return -1;
        return mc_emit_mov_acc_imm(ctx, 0);
    }

    /* ---- blend by immediate dword mask --------------------------------- */
    if (strcmp(op, "blend") == 0) {
        int imm;
        if (ac != 4) {
            mc_error(ctx, call, "vintrin<blend,...> takes (dst, a, b, imm8 dword mask)");
            return -1;
        }
        if (spec.nbytes == 64) {
            mc_error(ctx, call, "vintrin<blend,...> with 64-byte vectors is not emitted: "
                                "vpblendd's imm8 only names 8 dword lanes; use 16/32-byte "
                                "vectors or an explicit mask sequence");
            return -1;
        }
        dst = mc_simd_find_vec(ctx, call->data.call.args[0], &spec, "destination");
        a = mc_simd_find_vec(ctx, call->data.call.args[1], &spec, "first source");
        b = mc_simd_find_vec(ctx, call->data.call.args[2], &spec, "second source");
        if (!dst || !a || !b) return -1;
        if (!call->data.call.args[3] || call->data.call.args[3]->type != AST_LITERAL ||
            call->data.call.args[3]->data.literal.is_float) {
            mc_error(ctx, call, "vintrin<blend,...> needs a literal immediate mask");
            return -1;
        }
        imm = (int)(call->data.call.args[3]->data.literal.value.int_value & 0xFF);
        if (mc_simd_vec_load(ctx, &spec, a, s0, 0) != 0) return -1;
        if (mc_simd_vec_load(ctx, &spec, b, s1, 0) != 0) return -1;
        if (mc_simd_rrr(ctx, &spec, 3, 1, 0x02, s2, s0, s1, imm, 1) != 0) return -1;
        if (mc_simd_vec_store(ctx, &spec, dst, s2, 0) != 0) return -1;
        return mc_emit_mov_acc_imm(ctx, 0);
    }

    /* ---- three-source operations --------------------------------------- */
    if (ac != 3) {
        mc_error(ctx, call,
                 "vintrin<%s,...> is not a known SIMD intrinsic or needs 3 operands "
                 "(dst, a, b)", op);
        return -1;
    }
    dst = mc_simd_find_vec(ctx, call->data.call.args[0], &spec, "destination");
    a = mc_simd_find_vec(ctx, call->data.call.args[1], &spec, "first source");
    b = mc_simd_find_vec(ctx, call->data.call.args[2], &spec, "second source");
    if (!dst || !a || !b) return -1;
    if (mc_simd_vec_load(ctx, &spec, a, s0, 0) != 0) return -1;
    if (mc_simd_vec_load(ctx, &spec, b, s1, 0) != 0) return -1;

    if (spec.width == 512 &&
        (strcmp(op, "eq") == 0 || strcmp(op, "cmp") == 0 ||
         strcmp(op, "lt") == 0 || strcmp(op, "gt") == 0)) {
        /* EVEX.512 66 0F 76 writes a k-mask register, not a zmm; materialising a
         * zmm vector mask needs VPCMPD + VPMOVM2D (AVX-512DQ).  Keep the 512-bit
         * path honest instead of emitting a k-destination with a zmm register
         * number (which would be silently wrong). */
        mc_error(ctx, call,
                 "SIMD compare '%s' is not emitted for 64-byte vectors: AVX-512 "
                 "comparison targets a mask register (AVX-512DQ VPMOVM2D needed); use "
                 "16/32-byte vectors for eq/lt/gt", op);
        return -1;
    }
    if (strcmp(op, "add") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0xFE, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "sub") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0xFA, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "mul") == 0) {
        if (mc_simd_rrr(ctx, &spec, 2, 1, 0x40, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "and") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0xDB, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "or") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0xEB, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "xor") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0xEF, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "min") == 0) {
        if (mc_simd_rrr(ctx, &spec, 2, 1, spec.is_signed ? 0x39 : 0x3B, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "max") == 0) {
        if (mc_simd_rrr(ctx, &spec, 2, 1, spec.is_signed ? 0x3D : 0x3F, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "eq") == 0 || strcmp(op, "cmp") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0x76, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "gt") == 0) {
        if (spec.is_signed) {
            if (mc_simd_rrr(ctx, &spec, 1, 1, 0x66, s2, s0, s1, 0, 0) != 0) return -1;
        } else {
            if (mc_simd_gt_u32(ctx, &spec, s2, s0, s1) != 0) return -1;
        }
    } else if (strcmp(op, "lt") == 0) {
        if (spec.is_signed) {
            if (mc_simd_rrr(ctx, &spec, 1, 1, 0x66, s2, s1, s0, 0, 0) != 0) return -1;
        } else {
            if (mc_simd_gt_u32(ctx, &spec, s2, s1, s0) != 0) return -1;
        }
    } else if (strcmp(op, "packssdw") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0x6B, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "packusdw") == 0) {
        if (mc_simd_rrr(ctx, &spec, 2, 1, 0x2B, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "unpackld") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0x62, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "unpackhd") == 0) {
        if (mc_simd_rrr(ctx, &spec, 1, 1, 0x6A, s2, s0, s1, 0, 0) != 0) return -1;
    } else if (strcmp(op, "hadd") == 0) {
        if (spec.width == 512) {
            /* VPHADDD has no EVEX.512 encoding (AVX2-only); emitting the VEX
             * bytes with an EVEX prefix would be an invalid instruction. */
            mc_error(ctx, call, "SIMD 'hadd' is not available for 64-byte vectors: "
                                "VPHADDD is AVX2-only; use 16/32-byte vectors");
            return -1;
        }
        if (mc_simd_rrr(ctx, &spec, 2, 1, 0x02, s2, s0, s1, 0, 0) != 0) return -1;
    } else {
        mc_error(ctx, call, "unknown SIMD intrinsic 'vintrin<%s,...>': supported ops are "
                            "load/loada/store/storea/broadcast/broadcastm, add/sub/mul/"
                            "and/or/xor/not, shl/shr/sar/shlv/shrv/sarv, min/max/eq/lt/gt, "
                            "blend, packssdw/packusdw/unpackld/unpackhd/hadd", op);
        return -1;
    }
    if (mc_simd_vec_store(ctx, &spec, dst, s2, 0) != 0) return -1;
    return mc_emit_mov_acc_imm(ctx, 0);
}

/* ============================================================================
 * x86-64 type-directed scalar / floating-point operations.
 *
 * Value convention: a scalar's value lives in RAX (floating point values are
 * their raw IEEE-754 bits).  The binary helper expects the left operand in RCX
 * and the right in RAX and leaves the result in RAX, matching the existing
 * `pop rcx` protocol of mc_emit_expr.  RAX/RCX/RDX/XMM0/XMM1 are scratch; no
 * ICC extended register (RBX/RBP/R8-R15) is ever touched.
 * ========================================================================== */

/* 0F 8x rel32 conditional branch to a label.  cc uses the standard x86 codes
 * (2 = B/C, 3 = AE, 4 = E, 5 = NE, 8 = S, 0xA = P, 0xB = NP, ...). */
static int mc_emit_x86_jcc_label(McCtx *ctx, uint8_t cc, int label_id) {
    size_t off;
    if (!ctx) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, (uint8_t)(0x80 | (cc & 0x0F))) != 0) return -1;
    off = ctx->code.size;
    if (ctx->machine_bits == 16) {
        if (mc_emit_u16(&ctx->code, 0) != 0) return -1;
        return mc_add_branch_fixup(ctx, label_id, off, 2);
    }
    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
    return mc_add_branch_fixup(ctx, label_id, off, 4);
}

/* test r64, r64 (REX.W 85 /r) */
static int mc_x86_test_gpr_self(McCtx *ctx, int gpr) {
    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
    return mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | ((gpr & 7) << 3) | (gpr & 7)));
}

/* MOVQ xmm, r64 (to_xmm) / MOVQ r64, xmm (!to_xmm) -- 66 REX.W 0F 6E/7E /r */
static int mc_x86_movq_xmm_gpr(McCtx *ctx, int xmm, int gpr, int to_xmm) {
    uint8_t rex = 0x48;
    if (xmm >= 8) rex |= 0x04;
    if (gpr >= 8) rex |= 0x01;
    if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1;
    if (mc_emit_u8(&ctx->code, rex) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, (uint8_t)(to_xmm ? 0x6E : 0x7E)) != 0) return -1;
    return mc_emit_u8(&ctx->code,
                      (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}

/* MOVD xmm, r32 (to_xmm) / MOVD r32, xmm (!to_xmm) -- 66 0F 6E/7E /r */
static int mc_x86_movd_xmm_gpr(McCtx *ctx, int xmm, int gpr, int to_xmm) {
    uint8_t rex = 0;
    if (xmm >= 8) rex |= 0x04;
    if (gpr >= 8) rex |= 0x01;
    /* A REX prefix is only a prefix when bit 6 (0x40) is set.  Emitting the
     * bare extension bits (e.g. 0x01 for r8d) produced a stray `add [rdi], cx`
     * instead of `movd xmm2, r8d`: MOVD from r8/r9 -- i.e. a Float32 argument
     * in x64 register slot 2 or 3 -- corrupted code and data. */
    if (rex != 0) rex |= 0x40;
    if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1;
    if (rex && mc_emit_u8(&ctx->code, rex) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, (uint8_t)(to_xmm ? 0x6E : 0x7E)) != 0) return -1;
    return mc_emit_u8(&ctx->code,
                      (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}

/* FADD/FSUB/FMUL/FDIV xmm_dst, xmm_src (scalar double/single) */
static int mc_x86_fp_binop(McCtx *ctx, const char *op, int is_double, int dst, int src) {
    uint8_t opcode;
    if (!ctx || !op) return -1;
    if (strcmp(op, "+") == 0) opcode = 0x58;
    else if (strcmp(op, "-") == 0) opcode = 0x5C;
    else if (strcmp(op, "*") == 0) opcode = 0x59;
    else if (strcmp(op, "÷") == 0) opcode = 0x5E;
    else return -1;
    if (mc_emit_u8(&ctx->code, is_double ? 0xF2 : 0xF3) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, opcode) != 0) return -1;
    return mc_emit_u8(&ctx->code,
                      (uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}

/* UCOMISD/UCOMISS xmm_l, xmm_r (sets ZF/PF/CF; unordered sets all three) */
static int mc_x86_ucomis(McCtx *ctx, int is_double, int l, int r) {
    if (is_double && mc_emit_u8(&ctx->code, 0x66) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x2E) != 0) return -1;
    return mc_emit_u8(&ctx->code,
                      (uint8_t)(0xC0 | ((l & 7) << 3) | (r & 7)));
}

/* CVTSI2SD/CVTSI2SS xmm, r64 */
static int mc_x86_cvtsi2fp(McCtx *ctx, int is_double, int xmm, int gpr) {
    uint8_t rex = 0x48;
    if (xmm >= 8) rex |= 0x04;
    if (gpr >= 8) rex |= 0x01;
    if (mc_emit_u8(&ctx->code, is_double ? 0xF2 : 0xF3) != 0) return -1;
    if (mc_emit_u8(&ctx->code, rex) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x2A) != 0) return -1;
    return mc_emit_u8(&ctx->code,
                      (uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}

/* CVTTSD2SI/CVTTSS2SI r64, xmm (round toward zero) */
static int mc_x86_cvttp2si(McCtx *ctx, int is_double, int gpr, int xmm) {
    uint8_t rex = 0x48;
    if (xmm >= 8) rex |= 0x04;
    if (gpr >= 8) rex |= 0x01;
    if (mc_emit_u8(&ctx->code, is_double ? 0xF2 : 0xF3) != 0) return -1;
    if (mc_emit_u8(&ctx->code, rex) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x2C) != 0) return -1;
    return mc_emit_u8(&ctx->code,
                      (uint8_t)(0xC0 | ((gpr & 7) << 3) | (xmm & 7)));
}

/* CVTSS2SD / CVTSD2SS xmm_dst, xmm_src */
static int mc_x86_fp_convert(McCtx *ctx, int to_double, int dst, int src) {
    if (mc_emit_u8(&ctx->code, to_double ? 0xF3 : 0xF2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x5A) != 0) return -1;
    return mc_emit_u8(&ctx->code,
                      (uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}

/* Convert the integer/float value in `gpr` into XMM `xmm` as a double
 * (is_double) or single.  Clobbers `gpr` and RDX only on the unsigned path. */
static int mc_x86_int_to_fp(McCtx *ctx, int gpr, McScalarClass cls, int is_double, int xmm) {
    int l_high, l_done;
    if (!ctx) return -1;
    if (cls == MC_SC_F64) {
        if (mc_x86_movq_xmm_gpr(ctx, xmm, gpr, 1) != 0) return -1;
        if (!is_double) return mc_x86_fp_convert(ctx, 0, xmm, xmm);
        return 0;
    }
    if (cls == MC_SC_F32) {
        if (mc_x86_movd_xmm_gpr(ctx, xmm, gpr, 1) != 0) return -1;
        if (is_double) return mc_x86_fp_convert(ctx, 1, xmm, xmm);
        return 0;
    }
    if (cls == MC_SC_SINT) {
        return mc_x86_cvtsi2fp(ctx, is_double, xmm, gpr);
    }
    if (!is_double) {
        /* go through double, then narrow; the unsigned fix-up is exact there */
        if (mc_x86_int_to_fp(ctx, gpr, cls, 1, xmm) != 0) return -1;
        return mc_x86_fp_convert(ctx, 0, xmm, xmm);
    }
    /* Unsigned / Bool / Unknown: CVTSI2SD is signed, so values with bit 63 set
     * are halved (preserving the low bit) and the result is doubled. */
    l_high = mc_new_label(ctx);
    l_done = mc_new_label(ctx);
    if (l_high < 0 || l_done < 0) return -1;
    if (mc_x86_test_gpr_self(ctx, gpr) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x08 /* JS */, l_high) != 0) return -1;
    if (mc_x86_cvtsi2fp(ctx, 1, xmm, gpr) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_high) != 0) return -1;
    /* RDX = (gpr >> 1) | (gpr & 1); gpr itself is scratch at this point. */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (2 << 3) | (gpr & 7))) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xD1) != 0 ||
        mc_emit_u8(&ctx->code, 0xEA) != 0) return -1;                       /* shr rdx, 1 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)(0xE0 | (gpr & 7))) != 0 ||
        mc_emit_u8(&ctx->code, 0x01) != 0) return -1;                      /* and gpr, 1 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x09) != 0 ||
        mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (2 << 3) | (gpr & 7))) != 0) return -1; /* or rdx, gpr */
    if (mc_x86_cvtsi2fp(ctx, 1, xmm, 2) != 0) return -1;
    if (mc_x86_fp_binop(ctx, "+", 1, xmm, xmm) != 0) return -1;           /* x + x */
    return mc_bind_label(ctx, l_done);
}

/* Convert the float in XMM `xmm` to an integer in RAX, honouring target
 * signedness.  Values >= 2^63 take the unsigned offset path. */
static int mc_x86_fp_to_int(McCtx *ctx, int xmm, int is_double, McScalarClass cls) {
    int l_high, l_done;
    if (!ctx) return -1;
    if (cls == MC_SC_SINT) {
        return mc_x86_cvttp2si(ctx, is_double, 0, xmm);
    }
    if (cls != MC_SC_UINT && cls != MC_SC_BOOL && cls != MC_SC_UNKNOWN) return -1;
    l_high = mc_new_label(ctx);
    l_done = mc_new_label(ctx);
    if (l_high < 0 || l_done < 0) return -1;
    /* XMM1 = 2^63 (double 0x43E0000000000000, float 0x5F000000) */
    if (is_double) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xBA) != 0 ||
            mc_emit_u32(&ctx->code, 0x00000000u) != 0 ||
            mc_emit_u32(&ctx->code, 0x43E00000u) != 0) return -1;   /* mov rdx, imm64 */
        if (mc_x86_movq_xmm_gpr(ctx, 1, 2, 1) != 0) return -1;
    } else {
        if (mc_emit_u8(&ctx->code, 0xBA) != 0 ||
            mc_emit_u32(&ctx->code, 0x5F000000u) != 0) return -1;   /* mov edx, 0x5F000000 */
        if (mc_x86_movd_xmm_gpr(ctx, 1, 2, 1) != 0) return -1;
    }
    if (mc_x86_ucomis(ctx, is_double, xmm, 1) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x02 /* B/C: value < 2^63 (unordered too) */, l_high) != 0) return -1;
    /* value >= 2^63: (value - 2^63) + 0x8000... */
    if (is_double) {
        if (mc_x86_movq_xmm_gpr(ctx, 2, 0, 1) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xF2) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
            mc_emit_u8(&ctx->code, 0x5C) != 0 ||
            mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (2 << 3) | 1)) != 0) return -1; /* subsd xmm2,xmm1 */
    } else {
        if (mc_x86_movd_xmm_gpr(ctx, 2, 0, 1) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xF3) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
            mc_emit_u8(&ctx->code, 0x5C) != 0 ||
            mc_emit_u8(&ctx->code, (uint8_t)(0xC0 | (2 << 3) | 1)) != 0) return -1; /* subss xmm2,xmm1 */
    }
    if (mc_x86_cvttp2si(ctx, is_double, 0, 2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xBA) != 0 ||
        mc_emit_u32(&ctx->code, 0x00000000u) != 0 ||
        mc_emit_u32(&ctx->code, 0x80000000u) != 0) return -1;    /* mov rdx, 0x8000000000000000 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 ||
        mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;            /* add rax, rdx */
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_high) != 0) return -1;
    if (mc_x86_cvttp2si(ctx, is_double, 0, xmm) != 0) return -1;
    return mc_bind_label(ctx, l_done);
}

/* Narrow (or sign/zero-extend) RAX to the width named by `type_name`. */
static int mc_emit_x86_extend_acc_for_type(McCtx *ctx, const char *type_name, int sign) {
    char buf[128];
    const char *t;
    if (!ctx || !type_name) return 0;
    t = mc_unwrap_type_text(type_name, buf, sizeof(buf));
    if (!t) return 0;
    if (!mc_is_x64(ctx)) {
        /* 16/32-bit: extend AL/AX into AX/EAX without a REX.W prefix (REX.W is
         * an invalid prefix in 32-bit mode and would change the operand size). */
        if (strcmp(t, "Int8") == 0 || strcmp(t, "UInt8") == 0 ||
            strcmp(t, "i8") == 0 || strcmp(t, "u8") == 0 ||
            strcmp(t, "Bool") == 0 || strcmp(t, "bool") == 0) {
            return (mc_emit_u8(&ctx->code, 0x0F) ||
                    mc_emit_u8(&ctx->code, sign ? 0xBE : 0xB6) ||
                    mc_emit_u8(&ctx->code, 0xC0)) ? -1 : 0;
        }
        if (ctx->machine_bits == 32 &&
            (strcmp(t, "Int16") == 0 || strcmp(t, "UInt16") == 0 ||
             strcmp(t, "i16") == 0 || strcmp(t, "u16") == 0)) {
            return (mc_emit_u8(&ctx->code, 0x0F) ||
                    mc_emit_u8(&ctx->code, sign ? 0xBF : 0xB7) ||
                    mc_emit_u8(&ctx->code, 0xC0)) ? -1 : 0;
        }
        return 0;
    }
    if (strcmp(t, "Int8") == 0 || strcmp(t, "UInt8") == 0 ||
        strcmp(t, "i8") == 0 || strcmp(t, "u8") == 0 ||
        strcmp(t, "Bool") == 0 || strcmp(t, "bool") == 0) {
        if (sign) {
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
                mc_emit_u8(&ctx->code, 0xBE) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
            return 0;
        }
        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0 ||
            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        return 0;
    }
    if (strcmp(t, "Int16") == 0 || strcmp(t, "UInt16") == 0 ||
        strcmp(t, "i16") == 0 || strcmp(t, "u16") == 0) {
        if (sign) {
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
                mc_emit_u8(&ctx->code, 0xBF) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
            return 0;
        }
        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB7) != 0 ||
            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        return 0;
    }
    if (strcmp(t, "Int32") == 0 || strcmp(t, "i32") == 0) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x63) != 0 ||
            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;    /* movsxd rax, eax */
        return 0;
    }
    if (strcmp(t, "UInt32") == 0 || strcmp(t, "u32") == 0) {
        if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
        return 0;
    }
    return 0;
}

/* Convert the accumulator (RAX) to the named scalar type: `as` casts, typed
 * stores and compound-assignment result coercion all funnel through here. */
static int mc_emit_cast_acc_to_type_x86(McCtx *ctx, McScalarClass from, const char *target_type_name) {
    char buf[128];
    const char *t;
    McScalarClass to;
    if (!ctx || !target_type_name) return 0;
    t = mc_unwrap_type_text(target_type_name, buf, sizeof(buf));
    if (!t) return 0;
    to = mc_scalar_class_from_type_name(t);
    if (!mc_is_x64(ctx)) {
        /* 16/32-bit targets: no floating point, but integer `as` casts must keep
         * working.  Sign/zero extension into AX/EAX uses the same ModRM forms as
         * the x64 path minus the REX.W prefix; 32/64-bit names are identity. */
        if (to == MC_SC_F32 || to == MC_SC_F64) return -1;
        if (to == MC_SC_BOOL) {
            if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x95) != 0 ||
                mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
            return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0xB6) ||
                    mc_emit_u8(&ctx->code, 0xC0)) ? -1 : 0;
        }
        if (to == MC_SC_SINT || to == MC_SC_UINT) {
            int sign = (to == MC_SC_SINT);
            if (strcmp(t, "Int8") == 0 || strcmp(t, "UInt8") == 0 ||
                strcmp(t, "i8") == 0 || strcmp(t, "u8") == 0) {
                if (mc_emit_u8(&ctx->code, 0x0F) != 0 ||
                    mc_emit_u8(&ctx->code, sign ? 0xBE : 0xB6) != 0 ||
                    mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                return 0;
            }
            if (ctx->machine_bits != 16 &&
                (strcmp(t, "Int16") == 0 || strcmp(t, "UInt16") == 0 ||
                 strcmp(t, "i16") == 0 || strcmp(t, "u16") == 0)) {
                if (mc_emit_u8(&ctx->code, 0x0F) != 0 ||
                    mc_emit_u8(&ctx->code, sign ? 0xBF : 0xB7) != 0 ||
                    mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                return 0;
            }
            return 0;
        }
        return 0;
    }
    if (to == MC_SC_F64) {
        if (from == MC_SC_F32) {
            if (mc_x86_movd_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;
            if (mc_x86_fp_convert(ctx, 1, 0, 0) != 0) return -1;
            return mc_x86_movq_xmm_gpr(ctx, 0, 0, 0);
        }
        if (from == MC_SC_F64) return 0;
        if (mc_x86_int_to_fp(ctx, 0, from, 1, 0) != 0) return -1;
        return mc_x86_movq_xmm_gpr(ctx, 0, 0, 0);
    }
    if (to == MC_SC_F32) {
        if (from == MC_SC_F64) {
            if (mc_x86_movq_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;
            if (mc_x86_fp_convert(ctx, 0, 0, 0) != 0) return -1;
            return mc_x86_movd_xmm_gpr(ctx, 0, 0, 0);
        }
        if (from == MC_SC_F32) return 0;
        if (mc_x86_int_to_fp(ctx, 0, from, 0, 0) != 0) return -1;
        return mc_x86_movd_xmm_gpr(ctx, 0, 0, 0);
    }
    if (to == MC_SC_BOOL) {
        if (from == MC_SC_F32 || from == MC_SC_F64) {
            /* The value bits are in RAX; fp_to_int reads XMM0, so move them
             * there first (the SINT/UINT branch below already did this). */
            if (from == MC_SC_F64) {
                if (mc_x86_movq_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;
            } else {
                if (mc_x86_movd_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;
            }
            if (mc_x86_fp_to_int(ctx, 0, from == MC_SC_F64, MC_SC_SINT) != 0) return -1;
        }
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;    /* test rax, rax */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x95) != 0 ||
            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;    /* setne al */
        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0 ||
            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;    /* movzx eax, al */
        return 0;
    }
    if (to == MC_SC_SINT || to == MC_SC_UINT) {
        if (from == MC_SC_F32 || from == MC_SC_F64) {
            if (mc_x86_movq_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;   /* RRX.W movq works for both */
            if (mc_x86_fp_to_int(ctx, 0, from == MC_SC_F64, to) != 0) return -1;
        }
        return mc_emit_x86_extend_acc_for_type(ctx, t, to == MC_SC_SINT);
    }
    return 0;
}

/* Binary arithmetic/logical operation on the x86 accumulator convention
 * (left in RCX, right in RAX -> result in RAX). */
static int mc_emit_binary_reg_op_x86(McCtx *ctx, const char *op,
                                     McScalarClass lc, McScalarClass rc) {
    int is_signed;
    int lf, rf;
    int x64;
    if (!ctx || !op) return -1;
    x64 = mc_is_x64(ctx);
    lf = (lc == MC_SC_F32 || lc == MC_SC_F64);
    rf = (rc == MC_SC_F32 || rc == MC_SC_F64);
    if (lf || rf) {
        int is_double = (lc == MC_SC_F64 || rc == MC_SC_F64);
        if (!x64) return -1;   /* floating point is only implemented for x86-64 */
        if (strcmp(op, "+") != 0 && strcmp(op, "-") != 0 &&
            strcmp(op, "*") != 0 && strcmp(op, "÷") != 0)
            return -1;
        if (mc_x86_int_to_fp(ctx, 1, lc, is_double, 0) != 0) return -1;  /* left -> XMM0 */
        if (mc_x86_int_to_fp(ctx, 0, rc, is_double, 1) != 0) return -1;  /* right -> XMM1 */
        if (mc_x86_fp_binop(ctx, op, is_double, 0, 1) != 0) return -1;
        return is_double ? mc_x86_movq_xmm_gpr(ctx, 0, 0, 0)
                         : mc_x86_movd_xmm_gpr(ctx, 0, 0, 0);
    }
    is_signed = mc_scalar_op_signedness(lc, rc);
    if (strcmp(op, "+") == 0) {
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
        return 0;
    }
    if (strcmp(op, "-") == 0) {
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0x29) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
        return 0;
    }
    if (strcmp(op, "*") == 0) {
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xAF) != 0 ||
            mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
        return 0;
    }
    if (strcmp(op, "÷") == 0 || strcmp(op, "%") == 0) {
        if (x64) {
            if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;                 /* push rax (divisor) */
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;                 /* mov rax, rcx */
            if (is_signed) {
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x99) != 0) return -1; /* cqo */
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
                    mc_emit_u8(&ctx->code, 0x3C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0) return -1; /* idiv [rsp] */
            } else {
                if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1; /* xor edx,edx */
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
                    mc_emit_u8(&ctx->code, 0x34) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0) return -1; /* div [rsp] */
            }
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
                mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x08) != 0) return -1;     /* add rsp,8 */
            if (strcmp(op, "%") == 0) {
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
                    mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;             /* mov rax, rdx */
            }
            return 0;
        }
        /* 16/32-bit: divisor in BX/EBX, dividend in AX/EAX (see the historical
         * sequence).  Signedness is still type-directed. */
        if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC3) != 0) return -1; /* mov bx/ebx, ax/eax */
        if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; /* mov ax/eax, cx/ecx */
        if (is_signed) {
            if (mc_emit_u8(&ctx->code, 0x99) != 0) return -1;                 /* cwd/cdq */
        } else {
            if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1; /* xor dx/edx,dx/edx */
        }
        if (mc_emit_u8(&ctx->code, 0xF7) != 0 ||
            mc_emit_u8(&ctx->code, is_signed ? 0xFB : 0xF3) != 0) return -1;  /* idiv/div bx/ebx */
        if (strcmp(op, "%") == 0) {
            if (mc_emit_u8(&ctx->code, 0x89) != 0 ||
                mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;                 /* mov ax/eax, dx/edx */
        }
        return 0;
    }
    if (strcmp(op, "&") == 0 || strcmp(op, "|") == 0 || strcmp(op, "^") == 0) {
        uint8_t opcode = (strcmp(op, "&") == 0) ? 0x21 : (strcmp(op, "|") == 0 ? 0x09 : 0x31);
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, opcode) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
        return 0;
    }
    if (strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0) {
        /* xchg ax/eax/rax, cx/ecx/rcx -> AX = left, CL = count */
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0x91) != 0) return -1;
        if ((x64 && mc_emit_u8(&ctx->code, 0x48) != 0) ||
            mc_emit_u8(&ctx->code, 0xD3) != 0) return -1;
        if (strcmp(op, "<<") == 0) return mc_emit_u8(&ctx->code, 0xE0);       /* shl */
        if (lc == MC_SC_SINT) return mc_emit_u8(&ctx->code, 0xF8);            /* sar */
        return mc_emit_u8(&ctx->code, 0xE8);                                  /* shr */
    }
    return -1;
}

/* ============================================================================
 * Runtime floating-point printing (x86-64).
 *
 * A float value is printed with a deterministic, locale-free format shared with
 * the compile-time formatter (`mc_format_double_c`):
 *
 *   0 / -0                       zero, with the sign of negative zero
 *   nan / -nan, inf / -inf       IEEE-754 specials
 *   1.5, 0.25, 123456.789        fixed point, 6 fraction digits, trailing zeros
 *                                trimmed, for 1e-6 <= |x| < 1e18
 *   1.234568e+18, 1e-07          scientific otherwise (normalised mantissa,
 *                                at least two exponent digits)
 *
 * Input: RAX = the IEEE-754 bit pattern of a binary64.  The string is built in a
 * 96-byte stack frame (buffer [0,64), ip at 64, frac at 72, exp at 80, sci flag
 * at 88) and handed to the active print mode.  Only RAX/RCX/RDX/RSI/RDI/XMM0-2
 * are touched -- never an ICC extended register.
 * ========================================================================== */
static int mc_emit_print_cstr_x86(McCtx *ctx, McPrintMode mode) {
    if (!ctx) return -1;
    if (mode == MC_PRINT_MODE_UEFI) return -1;
    if (mc_emit_strlen_rdi_to_rsi(ctx) != 0) return -1;
    if (mode == MC_PRINT_MODE_EXE_PORTAL) return mc_emit_exe_portal_print_call(ctx);
    if (mode == MC_PRINT_MODE_WSYS_DBGPRINT) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
            mc_emit_u8(&ctx->code, 0xF1) != 0) return -1;   /* mov rcx, rsi */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
            mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x20) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
            mc_emit_u8(&ctx->code, 0x05) != 0 ||
            mc_emit_u32(&ctx->code, WSYS_IAT_MARK_DBGPRINT) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1;
        return mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0x83) ||
               mc_emit_u8(&ctx->code, 0xC4) || mc_emit_u8(&ctx->code, 0x20) ? -1 : 0;
    }
    if (mode == MC_PRINT_MODE_RAW) return mc_emit_raw_print_call(ctx);
    return mc_emit_syscall_print_call(ctx);
}

static int mc_emit_print_double_x86(McCtx *ctx, McPrintMode mode) {
    int l_special, l_zero, l_finite, l_abs_done, l_sci, l_loop_big, l_check_small;
    int l_sci_ready, l_do_fixed, l_find_div, l_write_ip, l_ip_done, l_frac_loop, l_no_carry;
    int l_trim, l_trim_done, l_trim_dot, l_exp_pos, l_exp_abs, l_exp_loop;
    int l_exp_copy, l_exp_copy_loop, l_exp_done, l_nul, l_done, l_inf, l_inf_neg, l_nan;
    if (!ctx || !mc_is_x64(ctx)) return -1;
    if (mode == MC_PRINT_MODE_UEFI) return -1;
    l_special = mc_new_label(ctx); l_zero = mc_new_label(ctx); l_finite = mc_new_label(ctx);
    l_abs_done = mc_new_label(ctx); l_sci = mc_new_label(ctx); l_loop_big = mc_new_label(ctx);
    l_check_small = mc_new_label(ctx); l_sci_ready = mc_new_label(ctx); l_do_fixed = mc_new_label(ctx);
    l_find_div = mc_new_label(ctx); l_write_ip = mc_new_label(ctx); l_ip_done = mc_new_label(ctx);
    l_frac_loop = mc_new_label(ctx); l_no_carry = mc_new_label(ctx); l_trim = mc_new_label(ctx);
    l_trim_done = mc_new_label(ctx); l_trim_dot = mc_new_label(ctx);
    l_exp_pos = mc_new_label(ctx); l_exp_abs = mc_new_label(ctx); l_exp_loop = mc_new_label(ctx);
    l_exp_copy = mc_new_label(ctx); l_exp_copy_loop = mc_new_label(ctx); l_exp_done = mc_new_label(ctx);
    l_nul = mc_new_label(ctx); l_done = mc_new_label(ctx); l_inf = mc_new_label(ctx);
    l_inf_neg = mc_new_label(ctx); l_nan = mc_new_label(ctx);
    if (l_nan < 0 || l_inf_neg < 0 || l_done < 0) return -1;

    /* exponent field == 0x7FF ? */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;                 /* mov rcx, rax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0 ||
        mc_emit_u8(&ctx->code, 0xE9) != 0 || mc_emit_u8(&ctx->code, 52) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x81) != 0 || mc_emit_u8(&ctx->code, 0xE1) != 0 ||
        mc_emit_u32(&ctx->code, 0x7FF) != 0) return -1;               /* and ecx, 0x7FF */
    if (mc_emit_u8(&ctx->code, 0x81) != 0 || mc_emit_u8(&ctx->code, 0xF9) != 0 ||
        mc_emit_u32(&ctx->code, 0x7FF) != 0) return -1;               /* cmp ecx, 0x7FF */
    if (mc_emit_x86_jcc_label(ctx, 0x04 /* JE */, l_special) != 0) return -1;
    /* |bits| == 0 ? */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xB9) != 0 ||
        mc_emit_u32(&ctx->code, 0xFFFFFFFFu) != 0 ||
        mc_emit_u32(&ctx->code, 0x7FFFFFFFu) != 0) return -1;         /* mov rcx, 0x7FFF... */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;                 /* test rcx, rax */
    if (mc_emit_x86_jcc_label(ctx, 0x04 /* JE */, l_zero) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_finite) != 0) return -1;

    /* --- specials ------------------------------------------------------- */
    if (mc_bind_label(ctx, l_special) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;                 /* mov rcx, rax */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0 ||
        mc_emit_u8(&ctx->code, 0xE1) != 0 || mc_emit_u8(&ctx->code, 12) != 0) return -1; /* shl rcx,12 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;                 /* test rcx, rcx */
    if (mc_emit_x86_jcc_label(ctx, 0x04 /* JE */, l_inf) != 0) return -1;
    /* NaN: sign ? "-nan" : "nan" */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;                 /* test rax, rax */
    if (mc_emit_x86_jcc_label(ctx, 0x08 /* JS */, l_nan) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "nan") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_nan) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "-nan") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    /* inf */
    if (mc_bind_label(ctx, l_inf) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x08 /* JS */, l_inf_neg) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "inf") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_inf_neg) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "-inf") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;

    /* --- zero ----------------------------------------------------------- */
    if (mc_bind_label(ctx, l_zero) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
    {
        int l_negzero = mc_new_label(ctx);
        if (l_negzero < 0) return -1;
        if (mc_emit_x86_jcc_label(ctx, 0x08 /* JS */, l_negzero) != 0) return -1;
        if (mc_emit_print_text(ctx, mode, "0") != 0) return -1;
        if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
        if (mc_bind_label(ctx, l_negzero) != 0) return -1;
        if (mc_emit_print_text(ctx, mode, "-0") != 0) return -1;
        if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    }

    /* --- finite, non-zero ---------------------------------------------- */
    if (mc_bind_label(ctx, l_finite) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, 0x60) != 0) return -1; /* sub rsp,96 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xE7) != 0) return -1;                 /* mov rdi, rsp */
    /* sign */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;                 /* test rax, rax */
    if (mc_emit_x86_jcc_label(ctx, 0x09 /* JNS */, l_abs_done) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, '-') != 0) return -1;                  /* mov byte [rdi], '-' */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;                 /* inc rdi */
    if (mc_bind_label(ctx, l_abs_done) != 0) return -1;
    /* XMM0 = |bits| */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xB9) != 0 ||
        mc_emit_u32(&ctx->code, 0xFFFFFFFFu) != 0 ||
        mc_emit_u32(&ctx->code, 0x7FFFFFFFu) != 0) return -1;         /* mov rcx, 0x7FFF... */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x21) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;                 /* and rcx, rax */
    if (mc_x86_movq_xmm_gpr(ctx, 0, 1, 1) != 0) return -1;
    /* |x| < 1e-6 ? */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0 ||
        mc_emit_u32(&ctx->code, 0xA0B5ED8Du) != 0 ||
        mc_emit_u32(&ctx->code, 0x3EB0C6F7u) != 0) return -1;
    if (mc_x86_movq_xmm_gpr(ctx, 1, 0, 1) != 0) return -1;
    if (mc_x86_ucomis(ctx, 1, 0, 1) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x02 /* JB */, l_sci) != 0) return -1;
    /* |x| >= 1e18 ? */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0 ||
        mc_emit_u32(&ctx->code, 0x674EC800u) != 0 ||
        mc_emit_u32(&ctx->code, 0x43ABC16Du) != 0) return -1;
    if (mc_x86_movq_xmm_gpr(ctx, 1, 0, 1) != 0) return -1;
    if (mc_x86_ucomis(ctx, 1, 0, 1) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x03 /* JAE */, l_sci) != 0) return -1;
    /* fixed: sci flag = 0 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 88) != 0 || mc_emit_u32(&ctx->code, 0) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_do_fixed) != 0) return -1;

    /* scientific: normalise to [1,10) and record the exponent in RSI */
    if (mc_bind_label(ctx, l_sci) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xF6) != 0) return -1; /* xor esi,esi */
    if (mc_bind_label(ctx, l_loop_big) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0 ||
        mc_emit_u32(&ctx->code, 0x00000000u) != 0 ||
        mc_emit_u32(&ctx->code, 0x40240000u) != 0) return -1;         /* mov rax, 10.0 */
    if (mc_x86_movq_xmm_gpr(ctx, 1, 0, 1) != 0) return -1;
    if (mc_x86_ucomis(ctx, 1, 0, 1) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x02 /* JB */, l_check_small) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xF2) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
        mc_emit_u8(&ctx->code, 0x5E) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; /* divsd */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC6) != 0) return -1;                 /* inc rsi */
    if (mc_emit_jmp_label(ctx, l_loop_big) != 0) return -1;
    if (mc_bind_label(ctx, l_check_small) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xB8) != 0 ||
        mc_emit_u32(&ctx->code, 0x00000000u) != 0 ||
        mc_emit_u32(&ctx->code, 0x3FF00000u) != 0) return -1;         /* mov rax, 1.0 */
    if (mc_x86_movq_xmm_gpr(ctx, 1, 0, 1) != 0) return -1;
    if (mc_x86_ucomis(ctx, 1, 0, 1) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x03 /* JAE */, l_sci_ready) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xF2) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
        mc_emit_u8(&ctx->code, 0x59) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; /* mulsd */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xCE) != 0) return -1;                 /* dec rsi */
    if (mc_emit_jmp_label(ctx, l_check_small) != 0) return -1;
    if (mc_bind_label(ctx, l_sci_ready) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x74) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 80) != 0) return -1;                   /* mov [rsp+80], rsi */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 88) != 0 || mc_emit_u32(&ctx->code, 1) != 0) return -1;

    /* --- fixed formatting of XMM0 (< 1e18, >= 1e-6 or normalised) ------- */
    if (mc_bind_label(ctx, l_do_fixed) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xF2) != 0 || mc_emit_u8(&ctx->code, 0x48) != 0 ||
        mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x2C) != 0 ||
        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;                 /* cvttsd2si rax,xmm0 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 64) != 0) return -1;                   /* mov [rsp+64], rax */
    if (mc_emit_u8(&ctx->code, 0xF2) != 0 || mc_emit_u8(&ctx->code, 0x48) != 0 ||
        mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x2A) != 0 ||
        mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;                 /* cvtsi2sd xmm1,rax */
    if (mc_emit_u8(&ctx->code, 0xF2) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
        mc_emit_u8(&ctx->code, 0x5C) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; /* subsd */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xBA) != 0 ||
        mc_emit_u32(&ctx->code, 0x00000000u) != 0 ||
        mc_emit_u32(&ctx->code, 0x412E8480u) != 0) return -1;         /* mov rdx, 1e6 */
    if (mc_x86_movq_xmm_gpr(ctx, 2, 2, 1) != 0) return -1;
    /* the multiply must scale the FRACTION in XMM0 by 1e6 */
    if (mc_emit_u8(&ctx->code, 0xF2) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
        mc_emit_u8(&ctx->code, 0x59) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mulsd xmm0,xmm2 */
    if (mc_emit_u8(&ctx->code, 0xF2) != 0 || mc_emit_u8(&ctx->code, 0x48) != 0 ||
        mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x2D) != 0 ||
        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;                 /* cvtsd2si rax,xmm0 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x3D) != 0 ||
        mc_emit_u32(&ctx->code, 1000000) != 0) return -1;             /* cmp rax, 1000000 */
    if (mc_emit_x86_jcc_label(ctx, 0x02 /* JB */, l_no_carry) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x2D) != 0 ||
        mc_emit_u32(&ctx->code, 1000000) != 0) return -1;             /* sub rax, 1000000 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 64) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0) return -1;
    if (mc_bind_label(ctx, l_no_carry) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 72) != 0) return -1;                   /* mov [rsp+72], rax */

    /* integer part: find the highest power of ten, then write digits forward */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC7) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0 || mc_emit_u32(&ctx->code, 1) != 0) return -1; /* mov rcx,1 */
    if (mc_bind_label(ctx, l_find_div) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 64) != 0) return -1;                   /* mov rax,[rsp+64] */
    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
        mc_emit_u8(&ctx->code, 0xF1) != 0) return -1;                 /* div rcx */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xF8) != 0 || mc_emit_u8(&ctx->code, 10) != 0) return -1; /* cmp rax,10 */
    if (mc_emit_x86_jcc_label(ctx, 0x02 /* JB */, l_write_ip) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x6B) != 0 ||
        mc_emit_u8(&ctx->code, 0xC9) != 0 || mc_emit_u8(&ctx->code, 10) != 0) return -1; /* imul rcx,rcx,10 */
    if (mc_emit_jmp_label(ctx, l_find_div) != 0) return -1;
    if (mc_bind_label(ctx, l_write_ip) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 64) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
        mc_emit_u8(&ctx->code, 0xF1) != 0) return -1;                 /* div rcx -> digit in rax */
    if (mc_emit_u8(&ctx->code, 0x04) != 0 || mc_emit_u8(&ctx->code, '0') != 0) return -1; /* add al,'0' */
    if (mc_emit_u8(&ctx->code, 0x88) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0) return -1; /* mov [rdi],al */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;                 /* inc rdi */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x54) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 64) != 0) return -1;                   /* mov [rsp+64], rdx */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xF9) != 0 || mc_emit_u8(&ctx->code, 1) != 0) return -1; /* cmp rcx,1 */
    if (mc_emit_x86_jcc_label(ctx, 0x04 /* JE */, l_ip_done) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;                 /* mov rax, rcx */
    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xB9) != 0 || mc_emit_u32(&ctx->code, 10) != 0) return -1; /* mov ecx,10 */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
        mc_emit_u8(&ctx->code, 0xF1) != 0) return -1;                 /* div rcx */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;                 /* mov rcx, rax */
    if (mc_emit_jmp_label(ctx, l_write_ip) != 0) return -1;

    if (mc_bind_label(ctx, l_ip_done) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, '.') != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xBE) != 0 || mc_emit_u32(&ctx->code, 6) != 0) return -1;   /* mov esi,6 */
    if (mc_emit_u8(&ctx->code, 0xB9) != 0 || mc_emit_u32(&ctx->code, 100000) != 0) return -1;
    if (mc_bind_label(ctx, l_frac_loop) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 72) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
        mc_emit_u8(&ctx->code, 0xF1) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x04) != 0 || mc_emit_u8(&ctx->code, '0') != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x88) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0x54) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 72) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xB9) != 0 || mc_emit_u32(&ctx->code, 10) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
        mc_emit_u8(&ctx->code, 0xF1) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xCE) != 0) return -1;                 /* dec rsi */
    if (mc_emit_x86_jcc_label(ctx, 0x05 /* JNE */, l_frac_loop) != 0) return -1;

    /* trim trailing zeros, then a now-trailing decimal point */
    if (mc_bind_label(ctx, l_trim) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x80) != 0 || mc_emit_u8(&ctx->code, 0x7F) != 0 ||
        mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, '0') != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x05 /* JNE */, l_trim_done) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xCF) != 0) return -1;                 /* dec rdi */
    if (mc_emit_jmp_label(ctx, l_trim) != 0) return -1;
    if (mc_bind_label(ctx, l_trim_done) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x80) != 0 || mc_emit_u8(&ctx->code, 0x7F) != 0 ||
        mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, '.') != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x05 /* JNE */, l_trim_dot) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xCF) != 0) return -1;
    if (mc_bind_label(ctx, l_trim_dot) != 0) return -1;
    /* scientific exponent suffix? */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0x7C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 88) != 0 || mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x04 /* JE */, l_nul) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 80) != 0) return -1;                   /* mov rax,[rsp+80] */
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, 'e') != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x09 /* JNS */, l_exp_pos) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, '-') != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
        mc_emit_u8(&ctx->code, 0xD8) != 0) return -1;                 /* neg rax */
    if (mc_emit_jmp_label(ctx, l_exp_abs) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_pos) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, '+') != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_abs) != 0) return -1;
    /* digits backwards into [rsp+32, rsp+48) */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x74) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 48) != 0) return -1;                   /* lea rsi,[rsp+48] */
    if (mc_emit_u8(&ctx->code, 0xB9) != 0 || mc_emit_u32(&ctx->code, 10) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_loop) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xD2) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0 ||
        mc_emit_u8(&ctx->code, 0xF1) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x80) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0 ||
        mc_emit_u8(&ctx->code, '0') != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xCE) != 0) return -1;                 /* dec rsi */
    if (mc_emit_u8(&ctx->code, 0x88) != 0 || mc_emit_u8(&ctx->code, 0x16) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x05 /* JNE */, l_exp_loop) != 0) return -1;
    /* at least two digits */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x44) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 48) != 0) return -1;                   /* lea rax,[rsp+48] */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x29) != 0 ||
        mc_emit_u8(&ctx->code, 0xF0) != 0) return -1;                 /* sub rax, rsi */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xF8) != 0 || mc_emit_u8(&ctx->code, 2) != 0) return -1;
    if (mc_emit_x86_jcc_label(ctx, 0x03 /* JAE */, l_exp_copy) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xCE) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x06) != 0 ||
        mc_emit_u8(&ctx->code, '0') != 0) return -1;
    if (mc_bind_label(ctx, l_exp_copy) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
        mc_emit_u8(&ctx->code, 0x54) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 48) != 0) return -1;                   /* lea rdx,[rsp+48] */
    if (mc_bind_label(ctx, l_exp_copy_loop) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x39) != 0 ||
        mc_emit_u8(&ctx->code, 0xD6) != 0) return -1;                 /* cmp rsi, rdx */
    if (mc_emit_x86_jcc_label(ctx, 0x03 /* JAE */, l_exp_done) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x8A) != 0 || mc_emit_u8(&ctx->code, 0x06) != 0) return -1; /* mov al,[rsi] */
    if (mc_emit_u8(&ctx->code, 0x88) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0) return -1; /* mov [rdi],al */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC6) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 ||
        mc_emit_u8(&ctx->code, 0xC7) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_exp_copy_loop) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_done) != 0) return -1;

    if (mc_bind_label(ctx, l_nul) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0xC6) != 0 || mc_emit_u8(&ctx->code, 0x07) != 0 ||
        mc_emit_u8(&ctx->code, 0) != 0) return -1;                     /* NUL */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 ||
        mc_emit_u8(&ctx->code, 0xE7) != 0) return -1;                 /* mov rdi, rsp */
    if (mc_emit_print_cstr_x86(ctx, mode) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x60) != 0) return -1; /* add rsp,96 */

    if (mc_bind_label(ctx, l_done) != 0) return -1;
    return 0;
}

/* ============================================================================
 * Runtime floating-point printing (AArch64).  Same format and algorithm as the
 * x86-64 emitter (`mc_emit_print_double_x86`); the value bits arrive in X0 and
 * the finished NUL-terminated string is printed through mc_emit_print_buffer.
 * ========================================================================== */
static int mc_emit_print_double_a64(McCtx *ctx, McPrintMode mode) {
    int l_special, l_zero, l_finite, l_abs_done, l_sci, l_loop_big, l_check_small;
    int l_sci_ready, l_do_fixed, l_find_div, l_write_ip, l_ip_done, l_frac_loop, l_no_carry;
    int l_trim, l_trim_done, l_trim_dot, l_exp_pos, l_exp_abs, l_exp_loop;
    int l_exp_copy, l_exp_copy_loop, l_exp_done, l_nul, l_done, l_inf, l_inf_neg, l_nan;
    int l_negzero;
    if (!ctx || !mc_is_aarch64(ctx)) return -1;
    l_special = mc_new_label(ctx); l_zero = mc_new_label(ctx); l_finite = mc_new_label(ctx);
    l_abs_done = mc_new_label(ctx); l_sci = mc_new_label(ctx); l_loop_big = mc_new_label(ctx);
    l_check_small = mc_new_label(ctx); l_sci_ready = mc_new_label(ctx); l_do_fixed = mc_new_label(ctx);
    l_find_div = mc_new_label(ctx); l_write_ip = mc_new_label(ctx); l_ip_done = mc_new_label(ctx);
    l_frac_loop = mc_new_label(ctx); l_no_carry = mc_new_label(ctx); l_trim = mc_new_label(ctx);
    l_trim_done = mc_new_label(ctx); l_trim_dot = mc_new_label(ctx);
    l_exp_pos = mc_new_label(ctx); l_exp_abs = mc_new_label(ctx); l_exp_loop = mc_new_label(ctx);
    l_exp_copy = mc_new_label(ctx); l_exp_copy_loop = mc_new_label(ctx); l_exp_done = mc_new_label(ctx);
    l_nul = mc_new_label(ctx); l_done = mc_new_label(ctx); l_inf = mc_new_label(ctx);
    l_inf_neg = mc_new_label(ctx); l_nan = mc_new_label(ctx);
    l_negzero = mc_new_label(ctx);
    if (l_nan < 0 || l_inf_neg < 0 || l_done < 0) return -1;

    /* X6 = raw bits; exponent field == 0x7FF ? */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_mov_reg(6, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ubfx_reg(1, 6, 52, 11)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 2, 0x7FF) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(1, 2)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 0 /* EQ */, l_special) != 0) return -1;
    /* |bits| == 0 ?  (shift the sign bit out) */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_lsl_imm(1, 6, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(1)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 0 /* EQ */, l_zero) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_finite) != 0) return -1;

    /* --- specials ------------------------------------------------------- */
    if (mc_bind_label(ctx, l_special) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_lsl_imm(1, 6, 12)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(1)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 0 /* EQ */, l_inf) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(6)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 4 /* MI: sign bit set */, l_nan) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "nan") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_nan) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "-nan") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_inf) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(6)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 4 /* MI */, l_inf_neg) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "inf") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_inf_neg) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "-inf") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;

    /* --- zero ----------------------------------------------------------- */
    if (mc_bind_label(ctx, l_zero) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(6)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 4 /* MI */, l_negzero) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "0") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;
    if (mc_bind_label(ctx, l_negzero) != 0) return -1;
    if (mc_emit_print_text(ctx, mode, "-0") != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_done) != 0) return -1;

    /* --- finite, non-zero ---------------------------------------------- */
    if (mc_bind_label(ctx, l_finite) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, 96)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 31, 0)) != 0) return -1;  /* X5 = SP */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(6)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 5 /* PL */, l_abs_done) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, '-') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 5, 1)) != 0) return -1;
    if (mc_bind_label(ctx, l_abs_done) != 0) return -1;
    /* D0 = |value| */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_lsl_imm(1, 6, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_lsr_imm(1, 1, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(0, 1)) != 0) return -1;
    /* |x| < 1e-6 ? */
    if (mc_emit_a64_load_imm_reg(ctx, 9, 0x3EB0C6F7A0B5ED8DULL) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(1, 9)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp(0, 1, 1)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 4 /* MI */, l_sci) != 0) return -1;
    /* |x| >= 1e18 ? */
    if (mc_emit_a64_load_imm_reg(ctx, 9, 0x43ABC16D674EC800ULL) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(1, 9)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp(0, 1, 1)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 10 /* GE */, l_sci) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(31, 31, 88, 8)) != 0) return -1;  /* fixed flag */
    if (mc_emit_jmp_label(ctx, l_do_fixed) != 0) return -1;

    /* scientific: normalise to [1,10), exponent in X7 */
    if (mc_bind_label(ctx, l_sci) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 7, 0) != 0) return -1;
    if (mc_bind_label(ctx, l_loop_big) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, 0x4024000000000000ULL) != 0) return -1;  /* 10.0 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(1, 9)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp(0, 1, 1)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 4 /* MI */, l_check_small) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fdiv(0, 0, 1, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(7, 7, 1)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_loop_big) != 0) return -1;
    if (mc_bind_label(ctx, l_check_small) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, 0x3FF0000000000000ULL) != 0) return -1;  /* 1.0 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(1, 9)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fcmp(0, 1, 1)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 10 /* GE */, l_sci_ready) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fmul(0, 0, 1, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(7, 7, 1)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_check_small) != 0) return -1;
    if (mc_bind_label(ctx, l_sci_ready) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(7, 31, 80, 8)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 1, 1) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(1, 31, 88, 8)) != 0) return -1;

    /* --- fixed formatting ---------------------------------------------- */
    if (mc_bind_label(ctx, l_do_fixed) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fcvtzs(3, 0, 1, 1)) != 0) return -1;   /* X3 = ip */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(3, 31, 64, 8)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_scvtf(1, 3, 1, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fsub(0, 0, 1, 1)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, 0x412E848000000000ULL) != 0) return -1;     /* 1e6 */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fmov_d_from_x(1, 9)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fmul(0, 0, 1, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_fcvtns(4, 0, 1, 1)) != 0) return -1;   /* round-nearest */
    if (mc_emit_a64_load_imm_reg(ctx, 1, 1000000) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(4, 1)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 11 /* LT */, l_no_carry) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_reg(4, 4, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(1, 31, 64, 8)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(1, 1, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(1, 31, 64, 8)) != 0) return -1;
    if (mc_bind_label(ctx, l_no_carry) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(4, 31, 72, 8)) != 0) return -1;

    /* integer digits */
    if (mc_emit_a64_load_imm_reg(ctx, 1, 1) != 0) return -1;                          /* divisor */
    if (mc_bind_label(ctx, l_find_div) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(3, 31, 64, 8)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_udiv_reg(2, 3, 1)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, 10) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(2, 9)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 3 /* LO */, l_write_ip) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 2, 10) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_mul(1, 1, 2)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_find_div) != 0) return -1;
    if (mc_bind_label(ctx, l_write_ip) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(3, 31, 64, 8)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_udiv_reg(2, 3, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_msub_reg(4, 3, 2, 1)) != 0) return -1;   /* X4 = rem */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(2, 2, 48)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(2, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 5, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(4, 31, 64, 8)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, 1) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(1, 9)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 0 /* EQ */, l_ip_done) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 2, 10) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_udiv_reg(1, 1, 2)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_write_ip) != 0) return -1;

    if (mc_bind_label(ctx, l_ip_done) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, '.') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 5, 1)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 6, 6) != 0) return -1;                          /* counter */
    if (mc_emit_a64_load_imm_reg(ctx, 1, 100000) != 0) return -1;
    if (mc_bind_label(ctx, l_frac_loop) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(4, 31, 72, 8)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_udiv_reg(2, 4, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_msub_reg(3, 4, 2, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(2, 2, 48)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(2, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 5, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_str_imm(3, 31, 72, 8)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 2, 10) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_udiv_reg(1, 1, 2)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(6, 6, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(6)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 1 /* NE */, l_frac_loop) != 0) return -1;

    /* trim trailing zeros */
    if (mc_bind_label(ctx, l_trim) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(1, 5, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldrb_imm(9, 1, 0)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 2, '0') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(9, 2)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 1 /* NE */, l_trim_done) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(5, 5, 1)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_trim) != 0) return -1;
    if (mc_bind_label(ctx, l_trim_done) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(1, 5, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldrb_imm(9, 1, 0)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 2, '.') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(9, 2)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 1 /* NE */, l_trim_dot) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(5, 5, 1)) != 0) return -1;
    if (mc_bind_label(ctx, l_trim_dot) != 0) return -1;
    /* scientific suffix? */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(1, 31, 88, 8)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(1)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 0 /* EQ */, l_nul) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(7, 31, 80, 8)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, 'e') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 5, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(7)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 10 /* GE */, l_exp_pos) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, '-') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 5, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_neg_reg(7, 7)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_exp_abs) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_pos) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, '+') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 5, 1)) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_abs) != 0) return -1;
    /* exponent digits backwards into [SP+32, SP+48) */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(6, 31, 48)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 1, 10) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_loop) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_udiv_reg(2, 7, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_msub_reg(3, 7, 2, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(3, 3, 48)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(6, 6, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(3, 6, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_mov_reg(7, 2)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_imm0(7)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 1 /* NE */, l_exp_loop) != 0) return -1;
    /* at least two digits */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(1, 31, 48)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_reg(1, 1, 6)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 2, 2) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(1, 2)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 10 /* GE */, l_exp_copy) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(6, 6, 1)) != 0) return -1;
    if (mc_emit_a64_load_imm_reg(ctx, 9, '0') != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 6, 0)) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_copy) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(2, 31, 48)) != 0) return -1;   /* limit */
    if (mc_bind_label(ctx, l_exp_copy_loop) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_cmp_reg(6, 2)) != 0) return -1;
    if (mc_emit_a64_bcond_label(ctx, 10 /* GE */, l_exp_done) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldrb_imm(9, 6, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(9, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(6, 6, 1)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(5, 5, 1)) != 0) return -1;
    if (mc_emit_jmp_label(ctx, l_exp_copy_loop) != 0) return -1;
    if (mc_bind_label(ctx, l_exp_done) != 0) return -1;

    if (mc_bind_label(ctx, l_nul) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_strb_imm(31, 5, 0)) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(0, 31, 0)) != 0) return -1;    /* X0 = SP */
    if (mc_emit_print_buffer(ctx, mode, NULL, 0) != 0) return -1;
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, 96)) != 0) return -1;

    if (mc_bind_label(ctx, l_done) != 0) return -1;
    return 0;
}

static int mc_emit_print_double_runtime(McCtx *ctx, McPrintMode mode) {
    if (!ctx) return -1;
    if (mc_is_aarch64(ctx)) return mc_emit_print_double_a64(ctx, mode);
    if (mc_is_x64(ctx)) return mc_emit_print_double_x86(ctx, mode);
    mc_error(ctx, NULL, "floating-point printing requires a 64-bit target");
    return -1;
}

/* Type of a symbol's scalar value.  `reg<"rax", UInt64>` denotes a UInt64
 * binding; the register name is not a type. */
static const char *mc_symbol_scalar_type_name(const McSymbol *sym, char *buf, size_t n) {
    const char *t;
    if (!sym || !sym->type_name || !buf || n == 0) return NULL;
    t = mc_trim_type_prefixes(sym->type_name);
    if (strncmp(t, "reg<", 4) == 0) {
        const char *comma = strchr(t, ',');
        const char *gt = mc_matching_gt(t + 4);
        const char *begin, *end;
        size_t len;
        if (!comma) return NULL;
        begin = comma + 1;
        while (*begin == ' ' || *begin == '\t') begin++;
        end = gt ? gt : t + strlen(t);
        while (end > begin && (end[-1] == ' ' || end[-1] == '\t')) end--;
        len = (size_t)(end - begin);
        if (len == 0 || len >= n) return NULL;
        memcpy(buf, begin, len);
        buf[len] = '\0';
        return buf;
    }
    return t;
}

/* Coerce the accumulator value to `target_type_name` when the target's declared
 * type is known.  This is the single place where implicit int<->float and
 * narrow-integer conversions happen for assignments, declarations and returns. */
static int mc_emit_coerce_acc_to_type(McCtx *ctx, McScalarClass from, const char *target_type_name) {
    McScalarClass to;
    if (!ctx || !target_type_name) return 0;
    to = mc_scalar_class_from_type_name(target_type_name);
    if (to == MC_SC_UNKNOWN) return 0;
    if (from == to) return 0;
    if (mc_is_aarch64(ctx)) return mc_emit_cast_acc_to_type_a64(ctx, from, target_type_name);
    if (!mc_is_x64(ctx)) return 0;   /* 16/32-bit targets: integer conversions only */
    return mc_emit_cast_acc_to_type_x86(ctx, from, target_type_name);
}

/* Emit a condition expression and normalise it to a 0/1 integer in the
 * accumulator.  Non-float conditions already are; a float condition means
 * "value != 0.0" (so -0.0 is false and NaN is true), never "the bits are
 * non-zero". */
static int mc_emit_condition(McCtx *ctx, ASTNode *expr) {
    McScalarClass cls;
    if (!ctx || !expr) return -1;
    if (mc_emit_expr(ctx, expr) != 0) return -1;
    if (!mc_expr_float_width(ctx, expr)) return 0;
    cls = mc_expr_scalar_class(ctx, expr);
    return mc_emit_coerce_acc_to_type(ctx, cls, "Bool");
}

/* Result class of a compound (= binary) operation. */
static McScalarClass mc_compound_result_class(McScalarClass tcls, McScalarClass rcls) {
    if (tcls == MC_SC_F32 || tcls == MC_SC_F64 || rcls == MC_SC_F32 || rcls == MC_SC_F64)
        return (tcls == MC_SC_F64 || rcls == MC_SC_F64) ? MC_SC_F64 : MC_SC_F32;
    return mc_scalar_op_signedness(tcls, rcls) ? MC_SC_SINT : MC_SC_UINT;
}

/* ============================================================================
 * Compound assignment: <lvalue> op= <rhs>.
 *
 * The lvalue is evaluated EXACTLY ONCE (its address is materialised once and
 * kept on the machine stack while the right-hand side runs), so forms with side
 * effects -- `p\field += f()`, `a[i()] <<= n` -- are correct.  The old parser
 * dropped the operator entirely, which compiled `x += 3` as `x = 3`; a textual
 * `x = x + 3` rewrite would instead have evaluated `x` twice.
 * ========================================================================== */

static int mc_x86_load_rcx_from_rcx_ptr(McCtx *ctx, uint32_t width, const char *type_name) {
    int sign;
    if (!ctx) return -1;
    switch (width) {
        case 1:
            if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0 ||
                mc_emit_u8(&ctx->code, 0x09) != 0) return -1;
            break;
        case 2:
            if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB7) != 0 ||
                mc_emit_u8(&ctx->code, 0x09) != 0) return -1;
            break;
        case 4:
            if (mc_emit_u8(&ctx->code, 0x8B) != 0 || mc_emit_u8(&ctx->code, 0x09) != 0) return -1;
            break;
        default:
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
                mc_emit_u8(&ctx->code, 0x09) != 0) return -1;
            break;
    }
    sign = mc_type_name_is_signed_int(type_name);
    if (sign) {
        if (width == 1) {
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
                mc_emit_u8(&ctx->code, 0xBE) != 0 || mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;
        } else if (width == 2) {
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
                mc_emit_u8(&ctx->code, 0xBF) != 0 || mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;
        } else if (width == 4) {
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x63) != 0 ||
                mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;
        }
    }
    return 0;
}

static int mc_emit_compound_assignment_x86(McCtx *ctx, ASTNode *stmt) {
    ASTNode *target = stmt->data.assignment.left;
    ASTNode *rhs = stmt->data.assignment.right;
    const char *op = stmt->data.assignment.op;
    McScalarClass tcls = MC_SC_UNKNOWN;
    McScalarClass rcls;
    McScalarClass rescls;
    char typebuf[256];
    const char *target_type = NULL;
    uint32_t width = 8;
    int target_is_reg = 0;
    int reg_id = -1;
    int have_addr = 0;
    McSymbol *sym = NULL;

    if (!ctx || !target || !rhs || !op[0]) return -1;
    if (target->type == AST_PBIT_SLICE) {
        mc_error(ctx, stmt,
                 "compound assignment to a pbit slice is not supported: the read-modify-"
                 "write of a bit-field block has no defined value; assign the block");
        return -1;
    }
    rcls = mc_expr_scalar_class(ctx, rhs);

    if (target->type == AST_IDENT) {
        const char *name = target->data.ident.name;
        char reg_name[64];
        if (!name) return -1;
        sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
        if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, name);
        if (sym) {
            if (sym->kind == MC_SYM_CONST) {
                mc_error(ctx, stmt, "cannot assign to constant '%s'", name);
                return -1;
            }
            if (sym->kind == MC_SYM_VEC_ALIAS) {
                mc_error(ctx, stmt, "compound assignment to vector '%s' is not supported", name);
                return -1;
            }
            target_type = mc_symbol_scalar_type_name(sym, typebuf, sizeof(typebuf));
            if (!target_type) target_type = sym->type_name;
            tcls = mc_scalar_class_from_type_name(target_type);
            width = mc_type_size_from_name(ctx, sym->type_name);
            if (width == 0 || width > 8) width = 8;
            if (sym->kind == MC_SYM_REG_ALIAS) {
                target_is_reg = 1;
                reg_id = sym->reg_id;
                width = 8;
            } else if (sym->kind == MC_SYM_STACK || sym->kind == MC_SYM_PARAM ||
                       sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM) {
                if (mc_symbol_base_addr_to_rax(ctx, sym) != 0) return -1;
                have_addr = 1;
            } else {
                mc_error(ctx, stmt, "unsupported compound-assignment target '%s'", name);
                return -1;
            }
        } else {
            if (mc_reg_id_from_name(name) >= 0) {
                reg_id = mc_reg_id_from_name(name);
            } else if (mc_parse_reg_pseudo_any(name, reg_name, sizeof(reg_name)) == 0 &&
                       mc_reg_id_from_name(reg_name) >= 0) {
                reg_id = mc_reg_id_from_name(reg_name);
            }
            if (reg_id < 0) {
                mc_error(ctx, stmt, "undeclared compound-assignment target '%s'", name);
                return -1;
            }
            target_is_reg = 1;
            width = 8;
        }
    } else if (target->type == AST_ACCESS) {
        if (target->data.access.member &&
            strcmp(target->data.access.member, "[index]") == 0) {
            width = mc_access_index_elem_size(ctx, target);
            target_type = mc_access_runtime_type_name(ctx, target);
            if (mc_emit_indexed_address(ctx, target) != 0) return -1;
            have_addr = 1;
        } else {
            const char *ft = NULL;
            uint32_t fs = 0;
            if (mc_emit_address_of_access(ctx, target, &ft, &fs) != 0) return -1;
            target_type = ft;
            width = fs;
            have_addr = 1;
        }
        tcls = mc_scalar_class_from_type_name(target_type);
    } else {
        mc_error(ctx, stmt, "unsupported compound-assignment target (not a variable, field or element)");
        return -1;
    }
    if (width > 8) {
        mc_error(ctx, stmt,
                 "compound assignment requires a scalar target (the member is %u bytes)",
                 width);
        return -1;
    }
    if (width == 0) width = 8;
    rescls = mc_compound_result_class(tcls, rcls);

    if (target_is_reg) {
        if (mc_emit_mov_acc_from_reg_id(ctx, reg_id) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;          /* push old value */
        if (mc_emit_expr(ctx, rhs) != 0) return -1;
        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;          /* pop rcx = old */
        if (mc_emit_binary_reg_op_x86(ctx, op, tcls, rcls) != 0) {
            if (ctx->err[0] == '\0')
                mc_error(ctx, stmt, "operator '%s=' is not defined for this operand type", op);
            return -1;
        }
        if (mc_emit_coerce_acc_to_type(ctx, rescls, target_type) != 0) return -1;
        return mc_emit_mov_reg_id_from_acc(ctx, reg_id);
    }
    if (!have_addr) return -1;

    /* [rsp] = address; the RHS runs with the address parked on the stack. */
    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;              /* push address */
    if (mc_emit_expr(ctx, rhs) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;              /* push right */
    /* mov rcx, [rsp+8] ; load left at its declared width ; mov rax, [rsp] */
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0 ||
        mc_emit_u8(&ctx->code, 0x08) != 0) return -1;
    if (mc_x86_load_rcx_from_rcx_ptr(ctx, width, target_type) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8B) != 0 ||
        mc_emit_u8(&ctx->code, 0x04) != 0 || mc_emit_u8(&ctx->code, 0x24) != 0) return -1; /* mov rax,[rsp] */
    if (mc_emit_binary_reg_op_x86(ctx, op, tcls, rcls) != 0) {
        if (ctx->err[0] == '\0')
            mc_error(ctx, stmt, "operator '%s=' is not defined for this operand type", op);
        return -1;
    }
    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
        mc_emit_u8(&ctx->code, 0xC4) != 0 || mc_emit_u8(&ctx->code, 0x08) != 0) return -1; /* add rsp,8 */
    if (mc_emit_coerce_acc_to_type(ctx, rescls, target_type) != 0) return -1;
    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;              /* pop rcx = address */
    return mc_emit_store_acc_to_base_disp_width(ctx, 1, 0, width);
}

static int mc_emit_compound_assignment_a64(McCtx *ctx, ASTNode *stmt) {
    ASTNode *target = stmt->data.assignment.left;
    ASTNode *rhs = stmt->data.assignment.right;
    const char *op = stmt->data.assignment.op;
    McScalarClass tcls = MC_SC_UNKNOWN;
    McScalarClass rcls;
    McScalarClass rescls;
    char typebuf[256];
    const char *target_type = NULL;
    uint32_t width = 8;
    int target_is_reg = 0;
    int reg_id = -1;
    int have_addr = 0;
    McSymbol *sym = NULL;

    if (!ctx || !target || !rhs || !op[0]) return -1;
    if (target->type == AST_PBIT_SLICE) {
        mc_error(ctx, stmt, "compound assignment to a pbit slice is not supported");
        return -1;
    }
    rcls = mc_expr_scalar_class(ctx, rhs);
    if (target->type == AST_IDENT) {
        const char *name = target->data.ident.name;
        char reg_name[64];
        if (!name) return -1;
        sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
        if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, name);
        if (sym) {
            if (sym->kind == MC_SYM_CONST) {
                mc_error(ctx, stmt, "cannot assign to constant '%s'", name);
                return -1;
            }
            target_type = mc_symbol_scalar_type_name(sym, typebuf, sizeof(typebuf));
            if (!target_type) target_type = sym->type_name;
            tcls = mc_scalar_class_from_type_name(target_type);
            width = mc_type_size_from_name(ctx, sym->type_name);
            if (width == 0 || width > 8) width = 8;
            if (sym->kind == MC_SYM_REG_ALIAS) {
                target_is_reg = 1;
                reg_id = sym->reg_id;
                width = 8;
            } else if (sym->kind == MC_SYM_STACK || sym->kind == MC_SYM_PARAM ||
                       sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM) {
                if (sym->kind == MC_SYM_STACK) {
                    if (mc_emit_a64_stack_addr(ctx, 0, sym->stack_offset) != 0) return -1;
                } else if (mc_symbol_base_addr_to_rax(ctx, sym) != 0) {
                    return -1;
                }
                have_addr = 1;
            } else {
                mc_error(ctx, stmt, "unsupported compound-assignment target '%s'", name);
                return -1;
            }
        } else {
            reg_id = mc_a64_reg_id_from_name(name);
            if (reg_id < 0 && mc_parse_reg_pseudo_any(name, reg_name, sizeof(reg_name)) == 0)
                reg_id = mc_a64_reg_id_from_name(reg_name);
            if (reg_id < 0) {
                mc_error(ctx, stmt, "undeclared compound-assignment target '%s'", name);
                return -1;
            }
            target_is_reg = 1;
            width = 8;
        }
    } else if (target->type == AST_ACCESS) {
        if (target->data.access.member &&
            strcmp(target->data.access.member, "[index]") == 0) {
            width = mc_access_index_elem_size(ctx, target);
            target_type = mc_access_runtime_type_name(ctx, target);
            if (mc_emit_indexed_address(ctx, target) != 0) return -1;
            have_addr = 1;
        } else {
            McSymbol *obj_sym = NULL;
            McStructField *field = NULL;
            if (mc_resolve_access_layout(ctx, target, &obj_sym, &field) != 0 ||
                !obj_sym || !field) {
                mc_error(ctx, stmt,
                         "Cannot resolve field access '%s' for compound assignment on "
                         "AArch64 (the base must be a variable whose struct layout is "
                         "known)",
                         target->data.access.member ? target->data.access.member : "?");
                return -1;
            }
            if (mc_symbol_type_is_ptr_like(obj_sym)) {
                if (mc_symbol_pointer_base_to_rax(ctx, obj_sym) != 0) return -1;
            } else {
                if (mc_symbol_base_addr_to_rax(ctx, obj_sym) != 0) return -1;
            }
            if (field->offset != 0) {
                if (mc_emit_a64_adjust_reg_imm(ctx, 0, 0, (int32_t)field->offset) != 0)
                    return -1;
            }
            target_type = field->type_name;
            width = field->size;
            have_addr = 1;
        }
        tcls = mc_scalar_class_from_type_name(target_type);
    } else {
        mc_error(ctx, stmt, "unsupported compound-assignment target");
        return -1;
    }
    if (width > 8) {
        mc_error(ctx, stmt,
                 "compound assignment requires a scalar target (the member is %u bytes)",
                 width);
        return -1;
    }
    if (width == 0) width = 8;
    rescls = mc_compound_result_class(tcls, rcls);

    if (target_is_reg) {
        if (mc_emit_mov_acc_from_reg_id(ctx, reg_id) != 0) return -1;
        if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;
        if (mc_emit_expr(ctx, rhs) != 0) return -1;
        if (mc_emit_a64_pop_reg(ctx, 1) != 0) return -1;
        if (mc_emit_binary_reg_op_a64(ctx, op, tcls, rcls) != 0) {
            if (ctx->err[0] == '\0')
                mc_error(ctx, stmt, "operator '%s=' is not defined for this operand type", op);
            return -1;
        }
        if (mc_emit_coerce_acc_to_type(ctx, rescls, target_type) != 0) return -1;
        return mc_emit_mov_reg_id_from_acc(ctx, reg_id);
    }
    if (!have_addr) return -1;
    if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;              /* push address */
    if (mc_emit_expr(ctx, rhs) != 0) return -1;
    if (mc_emit_a64_push_reg(ctx, 0) != 0) return -1;              /* push right */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(1, 31, 16, 8)) != 0) return -1; /* X1 = address */
    if (mc_emit_a64_memop_disp(ctx, 1, 1, 1, 0, (int)width) != 0) return -1;          /* X1 = left */
    if (mc_type_name_is_signed_int(target_type)) {
        if (width == 1) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_sxtb_reg(1, 1)) != 0) return -1;
        } else if (width == 2) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_sxth_reg(1, 1)) != 0) return -1;
        } else if (width == 4) {
            if (mc_emit_a64_insn(&ctx->code, a64_insn_sxtw_reg(1, 1)) != 0) return -1;
        }
    }
    if (mc_emit_a64_insn(&ctx->code, a64_insn_ldr_imm(0, 31, 0, 8)) != 0) return -1;  /* X0 = right */
    if (mc_emit_a64_insn(&ctx->code, a64_insn_add_imm(31, 31, 16)) != 0) return -1;     /* drop right slot */
    if (mc_emit_binary_reg_op_a64(ctx, op, tcls, rcls) != 0) {
        if (ctx->err[0] == '\0')
            mc_error(ctx, stmt, "operator '%s=' is not defined for this operand type", op);
        return -1;
    }
    if (mc_emit_coerce_acc_to_type(ctx, rescls, target_type) != 0) return -1;
    if (mc_emit_a64_pop_reg(ctx, 1) != 0) return -1;               /* X1 = address */
    return mc_emit_a64_memop_disp(ctx, 0, 0, 1, 0, (int)width);
}

static int mc_emit_compound_assignment(McCtx *ctx, ASTNode *stmt) {
    if (!ctx || !stmt || stmt->type != AST_ASSIGNMENT) return -1;
    if (mc_is_aarch64(ctx)) return mc_emit_compound_assignment_a64(ctx, stmt);
    if (!mc_is_x64(ctx)) {
        mc_error(ctx, stmt, "compound assignment requires a 64-bit target");
        return -1;
    }
    return mc_emit_compound_assignment_x86(ctx, stmt);
}

static int mc_emit_expr(McCtx *ctx, ASTNode *expr) {
    const char *op;
    int i;
    if (expr->type == AST_PBIT_SLICE) {
        // Evaluate start offset of the slice
        McSymbol *sym;
        if (mc_is_aarch64(ctx)) {
            mc_error(ctx, expr, "pbit slices are not supported on AArch64");
            return -1;
        }
        sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, expr->data.pbit_slice.object->data.ident.name);
        if (!sym) return -1;
        if (expr->data.pbit_slice.is_full_block) {
            return mc_emit_load_acc_from_stack(ctx, sym->stack_offset);
        } else {
            if (mc_emit_expr(ctx, expr->data.pbit_slice.start_offset) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push start_offset
            if (mc_emit_load_acc_from_stack(ctx, sym->stack_offset) != 0) return -1; // rax = base
            if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (start_offset)
            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; // add rax, rcx
            return 0;
        }
    }
    int max_reg_args;
    if (!ctx || !expr) return mc_emit_mov_acc_imm(ctx, 0);
    if (mc_is_aarch64(ctx)) return mc_emit_expr_a64(ctx, expr);

    switch (expr->type) {
        case AST_LITERAL:
            if (expr->data.literal.is_float) {
                /* Keep the IEEE-754 bits (see mc_emit_expr_a64). */
                union { double d; uint64_t u; } bits;
                bits.d = expr->data.literal.value.float_value;
                return mc_emit_mov_acc_imm(ctx, (int64_t)bits.u);
            }
            if (expr->data.literal.is_string && expr->data.literal.value.str_value) {
                return mc_emit_cstring_ptr(ctx, expr->data.literal.value.str_value);
            }
            return mc_emit_mov_acc_imm(ctx, expr->data.literal.value.int_value);
        case AST_IMPLICIT_PARAM:
            return mc_emit_mov_acc_arg(ctx, expr->data.implicit_param.index);
        case AST_IDENT: {
            const char *name = expr->data.ident.name;
            McSymbol *sym;
            int reg_id;
            char reg_name[64];
            if (!name) return mc_emit_mov_acc_imm(ctx, 0);

            sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
            if (sym) {
                if (sym->kind == MC_SYM_PARAM) return mc_emit_mov_acc_arg(ctx, sym->param_index);
                if (sym->kind == MC_SYM_STACK) return mc_emit_load_acc_from_stack(ctx, sym->stack_offset);
                if (sym->kind == MC_SYM_REG_ALIAS) return mc_emit_mov_acc_from_reg_id(ctx, sym->reg_id);
                if (sym->kind == MC_SYM_VEC_ALIAS) return 0;
            }

            sym = mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, name);
            if (sym && sym->kind == MC_SYM_CONST) {
                return mc_emit_mov_acc_imm(ctx, (int64_t)sym->const_value);
            }

            sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, name);
            /* SD-5: a top-level scalar with no initialiser is placed in PulseMemory
             * (BSS) and registered as MC_SYM_PULSE_MEM, exactly like a no-init
             * array.  This path only accepted MC_SYM_GLOBAL, so reading such a
             * scalar by name reported "Undefined symbol" for a symbol that *was*
             * registered -- and in a unit that also declares other globals it made
             * the failure surface as some *other* symbol going undefined.  Both
             * kinds are materialised addresses and are read the same way. */
            if (sym && (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM)) {
                uint32_t width = mc_type_size_from_name(ctx, sym->type_name);
                if (width == 0 || width > 8) width = 8;
                if (mc_emit_global_addr(ctx, sym, 0) != 0) return -1;
                return mc_emit_load_acc_from_rax_disp(ctx, 0, width);
            }

            reg_id = mc_reg_id_from_name(name);
            if (reg_id >= 0) {
                return mc_emit_mov_acc_from_reg_id(ctx, reg_id);
            }
            if (mc_parse_reg_pseudo(name, reg_name, sizeof(reg_name)) == 0) {
                reg_id = mc_reg_id_from_name(reg_name);
                if (reg_id >= 0) return mc_emit_mov_acc_from_reg_id(ctx, reg_id);
            }
            if (strcmp(name, "__sizeof_result__") == 0) {
                return mc_emit_mov_acc_imm(ctx, 48); /* 兼容兜底 */
            }

            /* x86_64 符号重定位检查：判断标识符是否是本地函数，若是则直接通过 RIP 相对 LEA 寻址。
             * 支持前向引用：目标函数尚未发射时登记修正，待全部函数发射完成后回填。 */
            uint64_t func_off = 0;
            if (mc_ctx_find_func(ctx, name, &func_off) == 0) {
                return mc_emit_func_addr_lea(ctx, name, 0);
            }

            /* E-0.3: the ABI constants (status words, EightCC immediates, control
             * word bits, ICC slot, Sys/Info / Sys/MemT layouts) are built in, so a
             * name from the single authoritative table resolves even when the ABI
             * prelude was suppressed, and a misspelling is reported with the
             * nearest legal item instead of a bare "undefined symbol". */
            {
                const AbiConstant *abi = abi_constant_lookup(name);
                if (!abi) {
                    const AbiEightCC *icc = abi_eightcc_lookup(name);
                    if (icc) {
                        return mc_emit_mov_acc_imm(ctx, (int64_t)icc->immediate);
                    }
                } else {
                    return mc_emit_mov_acc_imm(ctx, (int64_t)abi->value);
                }
            }

            /* 未定义的标识符绝不允许静默编译为 `mov rax, 0`（R-02 的成因）：
             * 那会把符号解析失败伪装成合法常量，导致缺页/调用即三击。
             * T2.0.3 / Q6 裁定 (a)：未定义引用必须报错并给出符号名与行号。 */
            {
                int suggest_distance = 0;
                const char *suggest = abi_nearest_name(name, &suggest_distance);
                if (suggest) {
                    mc_error(ctx, expr,
                             "Undefined symbol '%s' referenced (closest ABI item: '%s', edit distance %d)",
                             name, suggest, suggest_distance);
                    return -1;
                }
            }
            mc_error(ctx, expr, "Undefined symbol '%s' referenced", name);
            return -1;
        }
        case AST_REFERENCE: {
            ASTNode *operand = expr->data.reference.operand;
            if (!operand) return mc_emit_mov_acc_imm(ctx, 0);
            
            /* === 新增修复：支持对数组下标访问（如 &buf[0]）的物理寻址计算 === */
            if (operand->type == AST_ACCESS && operand->data.access.member &&
                strcmp(operand->data.access.member, "[index]") == 0) {
                if (mc_emit_indexed_address(ctx, operand) == 0) {
                    return 0; /* 成功将 buf[0] 的绝对地址加载到 RAX */
                }
            }

            if (operand->type == AST_ACCESS) {
                const char *field_type = NULL;
                uint32_t field_size = 0;
                if (mc_emit_address_of_access(ctx, operand, &field_type, &field_size) == 0) return 0;
            }
            /* 工业级修复：支持获取局部变量的物理内存地址（LEA 指令） */
            if (operand->type == AST_IDENT) {
                const char *name = operand->data.ident.name;
                McSymbol *sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
                uint64_t func_off = 0;
                if (sym && sym->kind == MC_SYM_STACK) {
                    if (mc_is_aarch64(ctx)) {
                        return mc_emit_a64_adjust_reg_imm(ctx, 0, 29, sym->stack_offset);
                    } else {
                        if (ctx->machine_bits == 16) {
                            if (mc_emit_u8(&ctx->code, 0x8D) != 0) return -1;
                            if (sym->stack_offset >= -128 && sym->stack_offset <= 127) {
                                if (mc_emit_u8(&ctx->code, 0x46) != 0) return -1;
                                return mc_emit_u8(&ctx->code, (uint8_t)sym->stack_offset);
                            } else {
                                if (mc_emit_u8(&ctx->code, 0x86) != 0) return -1;
                                return mc_emit_u16(&ctx->code, (uint16_t)sym->stack_offset);
                            }
                        } else if (ctx->machine_bits == 32) {
                            if (mc_emit_u8(&ctx->code, 0x8D) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
                            return mc_emit_u32(&ctx->code, (uint32_t)sym->stack_offset);
                        } else {
                            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0) return -1;
                            if (sym->stack_offset >= -128 && sym->stack_offset <= 127) {
                                if (mc_emit_u8(&ctx->code, 0x45) != 0) return -1;
                                return mc_emit_u8(&ctx->code, (uint8_t)sym->stack_offset);
                            } else {
                                if (mc_emit_u8(&ctx->code, 0x85) != 0) return -1;
                                return mc_emit_u32(&ctx->code, (uint32_t)sym->stack_offset);
                            }
                        }
                    }
                }
                if (mc_is_x64(ctx) && mc_ctx_find_func(ctx, name, &func_off) == 0) {
                    if (ctx->target_format == FORMAT_EXE) {
                        return mc_emit_win64_callback_thunk_ptr(ctx, name);
                    }
                    /* 支持前向引用：目标函数尚未发射时登记修正，稍后回填 */
                    return mc_emit_func_addr_lea(ctx, name, 0);
                }
                /* `&<global>` 过去会落到静默的 `mov rax,0`（与 R-05 同源）。
                 * 正确行为是取该全局/脉动内存符号的物理地址。 */
                {
                    McSymbol *gsym = mc_find_symbol(ctx->global_symbols,
                                                    ctx->global_symbol_count, name);
                    if (gsym && (gsym->kind == MC_SYM_GLOBAL ||
                                 gsym->kind == MC_SYM_PULSE_MEM)) {
                        return mc_emit_global_addr(ctx, gsym, 0);
                    }
                    if (mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, name)) {
                        mc_error(ctx, expr,
                                 "Cannot take the address of constant '%s'", name);
                        return -1;
                    }
                    /* 未定义符号：绝不静默为 0（T2.0.3 / Q6 裁定 (a)）。 */
                    mc_error(ctx, expr,
                             "Undefined symbol '%s' in address-of expression", name);
                    return -1;
                }
            }
            /* 非标识符取址（如 `&(a+b)`）没有合法物理语义：明确报错而不是静默为 0。 */
            mc_error(ctx, expr, "Unsupported address-of operand");
            return -1;
        }
        case AST_TYPECAST: {
            McScalarClass from = mc_expr_scalar_class(ctx, expr->data.typecast.expr);
            if (mc_emit_expr(ctx, expr->data.typecast.expr) != 0) return -1;
            if (expr->data.typecast.target_type &&
                expr->data.typecast.target_type->type == AST_TYPE &&
                expr->data.typecast.target_type->data.type.name) {
                if (mc_emit_cast_acc_to_type_x86(ctx, from,
                                                 expr->data.typecast.target_type->data.type.name) != 0)
                    return -1;
            }
            return 0;
        }
        case AST_UNARY_OP:
            op = expr->data.unary_op.op;
            if (strcmp(op, "&") == 0) {
                ASTNode *operand = expr->data.unary_op.operand;
                if (operand && operand->type == AST_ACCESS &&
                    operand->data.access.member &&
                    strcmp(operand->data.access.member, "[index]") == 0) {
                    return mc_emit_indexed_address(ctx, operand);
                }
                if (operand && operand->type == AST_ACCESS) {
                    const char *ft = NULL;
                    uint32_t fs = 0;
                    return mc_emit_address_of_access(ctx, operand, &ft, &fs);
                }
                if (operand && operand->type == AST_IDENT && operand->data.ident.name) {
                    McSymbol *sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count,
                                                   operand->data.ident.name);
                    if (!sym) sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count,
                                                   operand->data.ident.name);
                    if (sym) return mc_symbol_base_addr_to_rax(ctx, sym);
                }
                return mc_emit_mov_acc_imm(ctx, 0);
            }
            if (mc_emit_expr(ctx, expr->data.unary_op.operand) != 0) return -1;
            if (strcmp(op, "*") == 0) {
                /* SD-1: `p: ptr<UInt32>` dereference must be a 32-bit load
                 * (`mov eax,[rax]`), not `movq (%rax),%rax`.  Before this, the
                 * bodies of Mem/LoadU8/U16/U32/U64 were byte-identical, so
                 * `Mem/LoadU32(mt + 0x08)` read `version || count` and Find/Module
                 * returned 2 ("the module table has no Entry.aki") for a table that
                 * contained it. */
                {
                    uint32_t dw = mc_deref_scalar_width(ctx, expr->data.unary_op.operand);
                    const char *pt = mc_pointer_pointee_name(ctx, expr->data.unary_op.operand);
                    if (mc_emit_deref_load(ctx, dw) != 0) return -1;
                    if (pt && mc_type_name_is_signed_int(pt))
                        return mc_emit_x86_extend_acc_for_type(ctx, pt, 1);
                    return 0;
                }
            } else if (strcmp(op, "-") == 0) {
                int fw = mc_expr_float_width(ctx, expr->data.unary_op.operand);
                if (fw) {
                    /* Flip the IEEE-754 sign bit; two's-complement NEG would
                     * scramble the exponent/mantissa of a float. */
                    if (fw == 8) {
                        if (mc_x86_movq_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xB9) != 0 ||
                            mc_emit_u32(&ctx->code, 0x00000000u) != 0 ||
                            mc_emit_u32(&ctx->code, 0x80000000u) != 0) return -1;   /* mov rcx, 1<<63 */
                        if (mc_x86_movq_xmm_gpr(ctx, 1, 1, 1) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x66) != 0 || mc_emit_u8(&ctx->code, 0x0F) != 0 ||
                            mc_emit_u8(&ctx->code, 0x57) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; /* xorpd */
                        return mc_x86_movq_xmm_gpr(ctx, 0, 0, 0);
                    }
                    if (mc_x86_movd_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xB9) != 0 ||
                        mc_emit_u32(&ctx->code, 0x80000000u) != 0) return -1;       /* mov ecx, 1<<31 */
                    if (mc_x86_movd_xmm_gpr(ctx, 1, 1, 1) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x57) != 0 ||
                        mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;               /* xorps */
                    return mc_x86_movd_xmm_gpr(ctx, 0, 0, 0);
                }
                if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                return (mc_emit_u8(&ctx->code, 0xF7) || mc_emit_u8(&ctx->code, 0xD8)) ? -1 : 0;
            } else if (strcmp(op, "!") == 0) {
                int fw = mc_expr_float_width(ctx, expr->data.unary_op.operand);
                if (fw) {
                    /* `!f` is (f == 0.0); NaN is truthy (converts to a non-zero
                     * integer sentinel), -0.0 is falsy. */
                    if (fw == 8) {
                        if (mc_x86_movq_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;
                    } else {
                        if (mc_x86_movd_xmm_gpr(ctx, 0, 0, 1) != 0) return -1;
                    }
                    if (mc_x86_fp_to_int(ctx, 0, fw == 8, MC_SC_SINT) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x85) != 0 ||
                        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x94) != 0 ||
                        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0xB6) ||
                            mc_emit_u8(&ctx->code, 0xC0)) ? -1 : 0;
                }
                if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x94) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0xB6) || mc_emit_u8(&ctx->code, 0xC0)) ? -1 : 0;
            } else if (strcmp(op, "~") == 0) {
                if (mc_expr_float_width(ctx, expr->data.unary_op.operand)) {
                    mc_error(ctx, expr, "operator '~' is not defined for floating point");
                    return -1;
                }
                if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                return (mc_emit_u8(&ctx->code, 0xF7) || mc_emit_u8(&ctx->code, 0xD0)) ? -1 : 0;
            }
            return 0;
        case AST_BINARY_OP:
            op = expr->data.binary_op.op;
            /* `&&` / `||` are short-circuit: the right operand is emitted inside
             * a branch, never with the left operand parked on the stack.  The
             * old shape (push left, then evaluate right) both evaluated the
             * right side unconditionally and misaligned RSP for any call in it
             * (Microsoft x64 requires RSP%16==0 at the call site), which crashed
             * `if a && Win32/...(...)`.  Float truthiness keeps the historical
             * path; integer/pointer Booleans use the branch form. */
            if ((strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) &&
                mc_expr_scalar_class(ctx, expr->data.binary_op.left) != MC_SC_F32 &&
                mc_expr_scalar_class(ctx, expr->data.binary_op.left) != MC_SC_F64 &&
                mc_expr_scalar_class(ctx, expr->data.binary_op.right) != MC_SC_F32 &&
                mc_expr_scalar_class(ctx, expr->data.binary_op.right) != MC_SC_F64) {
                int l_short = mc_new_label(ctx);
                int l_end = mc_new_label(ctx);
                if (l_short < 0 || l_end < 0) return -1;
                if (mc_emit_expr(ctx, expr->data.binary_op.left) != 0) return -1;
                if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* test rax, rax */
                if (mc_emit_jz_label(ctx, l_short) != 0) return -1;
                if (strcmp(op, "&&") == 0) {
                    if (mc_emit_expr(ctx, expr->data.binary_op.right) != 0) return -1;
                    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x95) != 0 ||
                        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;  /* setne al */
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0 ||
                        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;  /* movzx eax, al */
                    if (mc_emit_jmp_label(ctx, l_end) != 0) return -1;
                    if (mc_bind_label(ctx, l_short) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x31) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* xor eax, eax */
                } else {
                    if (mc_emit_mov_acc_imm(ctx, 1) != 0) return -1;
                    if (mc_emit_jmp_label(ctx, l_end) != 0) return -1;
                    if (mc_bind_label(ctx, l_short) != 0) return -1;
                    if (mc_emit_expr(ctx, expr->data.binary_op.right) != 0) return -1;
                    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x95) != 0 ||
                        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0 ||
                        mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                }
                return mc_bind_label(ctx, l_end);
            }
            if (mc_emit_expr(ctx, expr->data.binary_op.left) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
            if (mc_emit_expr(ctx, expr->data.binary_op.right) != 0) return -1;
            /* R-38（比较不得摧毁 RCX）+ R-54（比较不得摧毁弹性扩展寄存器通道）：
             *
             * R-38 时这里把统一的 `pop rcx; cmp rcx, rax` 换成 `pop r10; cmp r10, rax`，
             * 因为 SYSCALL 恰好把返回 RIP 交给 RCX，入口里第一个 `if` 就会摧毁它
             * （实测 rcx=0x0、iretq 弹全零帧 → #GP）。
             *
             * 但 R10 正是 EightCC 弹性扩展寄存器组（RBX/RBP/R8–R15）的一员
             * （docs/design/AethelOS内核直接调用规范设计-EightCC.md §1.2、
             * AethelOS/docs/ICC.md §2：`RBX/RBP/R8–R15` 在 ICC 路径上必须全程保持）。
             * `hardware { reg<"r10"> = v }` 之后只要出现一次 `==`/`<`/…，`pop r10`
             * 就会把作者刚装好的 R10 操作数通道换成左操作数，随后那条 ICC 调用
             * （0F 05）带着**错误的扩展寄存器**进入内核 —— 静默、无诊断。
             *
             * 修法（R-54）：比较**不再借用任何寄存器**。左操作数留在栈顶，
             * `cmp [rsp], rax`（48 39 04 24）算的正是 `左 - 右`，与
             * `cmp r10, rax` 的语义逐位相同；用完再用 `add rsp, 8` 平栈。
             * 这条规则与"作者是否声明 reg<> 绑定"无关，所以它对
             * RAX/RDI/RSI/RDX 之外的每一个 ICC 保持寄存器都是无条件的：
             * 编译器生成的比较序列永远不写 RBX/RBP/R8–R15。
             *
             * 其余算术/逻辑仍用 RCX（它们不承担"调用方寄存器需要跨表达式存活"
             * 的语义，且 R-47 的存储 scratch 会在 RCX 被绑定时让位给 R10）。
             * 16/32 位机器仍走历史编码（`41 5A` 在 32 位下解码为 inc ecx; pop edx）。 */
            {
                McScalarClass lc = mc_expr_scalar_class(ctx, expr->data.binary_op.left);
                McScalarClass rc = mc_expr_scalar_class(ctx, expr->data.binary_op.right);
                int is_cmp = strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
                             strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
                             strcmp(op, ">") == 0 || strcmp(op, ">=") == 0;
                int is_fp_cmp = is_cmp && (lc == MC_SC_F32 || lc == MC_SC_F64 ||
                                           rc == MC_SC_F32 || rc == MC_SC_F64);
                /* Integer comparisons read the left operand straight off the stack
                 * (`cmp [rsp], rax`, R-54) so no scratch register -- and in
                 * particular no ICC extended register -- is ever borrowed.
                 * Arithmetic and floating comparisons pop it into RCX. */
                if (is_cmp && !is_fp_cmp) {
                    if (!mc_is_x64(ctx)) {
                        if (mc_emit_u8(&ctx->code, 0x41) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x5A) != 0) return -1;
                    }
                } else {
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; /* pop rcx */
                }

                if (is_fp_cmp) {
                    /* UCOMISD/UCOMISS sets ZF/PF/CF; unordered sets all three,
                     * so the ordered predicates need the PF mask. */
                    int is_double = (lc == MC_SC_F64 || rc == MC_SC_F64);
                    if (mc_x86_int_to_fp(ctx, 1, lc, is_double, 0) != 0) return -1;
                    if (mc_x86_int_to_fp(ctx, 0, rc, is_double, 1) != 0) return -1;
                    if (mc_x86_ucomis(ctx, is_double, 0, 1) != 0) return -1;
                    if (strcmp(op, "==") == 0) {
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x94) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;   /* sete al */
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x9B) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;   /* setnp cl */
                        if (mc_emit_u8(&ctx->code, 0x20) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;   /* and al, cl */
                    } else if (strcmp(op, "!=") == 0) {
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x95) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;   /* setne al */
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x9A) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;   /* setp cl */
                        if (mc_emit_u8(&ctx->code, 0x08) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;   /* or al, cl */
                    } else if (strcmp(op, "<") == 0) {
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x92) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;   /* setb al */
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x9B) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;   /* setnp cl */
                        if (mc_emit_u8(&ctx->code, 0x20) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;   /* and al, cl */
                    } else if (strcmp(op, "<=") == 0) {
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x96) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;   /* setbe al */
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x9B) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;   /* setnp cl */
                        if (mc_emit_u8(&ctx->code, 0x20) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;   /* and al, cl */
                    } else if (strcmp(op, ">") == 0) {
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x97) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;   /* seta al */
                    } else {
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x93) != 0 ||
                            mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;   /* setae al */
                    }
                    return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0xB6) ||
                            mc_emit_u8(&ctx->code, 0xC0)) ? -1 : 0;
                }

                if (is_cmp) {
                    uint8_t setcc = 0x94;
                    int is_signed = mc_scalar_op_signedness(lc, rc);
                    if (mc_is_x64(ctx)) {
                        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x39) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x04) != 0) return -1;   /* ModR/M: [rsp] */
                        if (mc_emit_u8(&ctx->code, 0x24) != 0) return -1;   /* SIB: base = rsp */
                    } else {
                        if (mc_emit_u8(&ctx->code, 0x39) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1;
                    }
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
                    if (strcmp(op, "==") == 0) setcc = 0x94;                 /* sete  */
                    else if (strcmp(op, "!=") == 0) setcc = 0x95;            /* setne */
                    else if (strcmp(op, "<") == 0) setcc = is_signed ? 0x9C : 0x92;
                    else if (strcmp(op, "<=") == 0) setcc = is_signed ? 0x9E : 0x96;
                    else if (strcmp(op, ">") == 0) setcc = is_signed ? 0x9F : 0x97;
                    else setcc = is_signed ? 0x9D : 0x93;
                    if (mc_emit_u8(&ctx->code, setcc) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    /* SETcc already consumed the flags; only now drop the slot. */
                    if (mc_is_x64(ctx)) {
                        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x83) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0xC4) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x08) != 0) return -1;   /* add rsp, 8 */
                    }
                    return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0xB6) ||
                            mc_emit_u8(&ctx->code, 0xC0)) ? -1 : 0;
                }

                if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
                    /* Float truthiness is `value != 0.0` (NaN is true, -0.0 is
                     * false), not `bits != 0`. */
                    if (lc == MC_SC_F32 || lc == MC_SC_F64 ||
                        rc == MC_SC_F32 || rc == MC_SC_F64) {
                        if (rc == MC_SC_F32 || rc == MC_SC_F64) {
                            if (mc_emit_cast_acc_to_type_x86(ctx, rc, "Bool") != 0) return -1;
                        }
                        if (lc == MC_SC_F32 || lc == MC_SC_F64) {
                            if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;   /* push right */
                            if (mc_emit_u8(&ctx->code, 0x48) != 0 ||
                                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                                mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;   /* mov rax, rcx */
                            if (mc_emit_cast_acc_to_type_x86(ctx, lc, "Bool") != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0x48) != 0 ||
                                mc_emit_u8(&ctx->code, 0x89) != 0 ||
                                mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;   /* mov rcx, rax */
                            if (mc_emit_u8(&ctx->code, 0x58) != 0) return -1;   /* pop right */
                        }
                    }
                    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x95) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0 || mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;
                    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x95) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xB6) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    if (strcmp(op, "&&") == 0) {
                        if (mc_emit_u8(&ctx->code, 0x21) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
                    } else {
                        if (mc_emit_u8(&ctx->code, 0x09) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
                    }
                    return (mc_emit_u8(&ctx->code, 0x89) || mc_emit_u8(&ctx->code, 0xC8)) ? -1 : 0;
                }
                if (strcmp(op, "??") == 0) {
                    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC9) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x74) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, mc_is_x64(ctx) ? 0x03 : 0x02) != 0) return -1;
                    if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
                    return 0;
                }
                if (strcmp(op, "+") == 0 || strcmp(op, "-") == 0 ||
                    strcmp(op, "*") == 0 || strcmp(op, "÷") == 0 ||
                    strcmp(op, "%") == 0 || strcmp(op, "&") == 0 ||
                    strcmp(op, "|") == 0 || strcmp(op, "^") == 0 ||
                    strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0) {
                    int rc2 = mc_emit_binary_reg_op_x86(ctx, op, lc, rc);
                    if (rc2 != 0) {
                        if (ctx->err[0] == '\0') {
                            mc_error(ctx, expr,
                                     "operator '%s' is not defined for this operand type "
                                     "(floating point supports +, -, *, ÷ and comparisons)",
                                     op);
                        }
                        return -1;
                    }
                    return 0;
                }
            }
            /* 未支持/拼错的二元算符绝不静默返回（§8.1.4：不得让失败静默通过）。
             * 这里曾经是 `return 0`，把未实现的算符悄悄变成"只算右操作数"；
             * 除法 `/` 正是这样被静默吞掉的（HANDOVER R-21）。 */
            mc_error(ctx, expr, "Unsupported binary operator '%s'", op);
            return -1;
        case AST_CALL: {
            /* `vintrin<op,T,N>(...)` is a compiler intrinsic, not a call: it must be
             * intercepted before call-target resolution (which would otherwise
             * report an undefined function named 'vintrin<...>'). */
            if (expr->data.call.func && expr->data.call.func->type == AST_IDENT &&
                expr->data.call.func->data.ident.name &&
                strncmp(expr->data.call.func->data.ident.name, "vintrin<", 8) == 0) {
                return mc_emit_simd_intrinsic(ctx, expr);
            }
            /* `win/call(target, args...)` -- an indirect call through a function
             * address using the Microsoft x64 C ABI.  Intercepted before the
             * undefined-function path, which would otherwise treat it as a
             * (silently) unresolved external symbol. */
            if (expr->data.call.func && expr->data.call.func->type == AST_IDENT &&
                expr->data.call.func->data.ident.name &&
                mc_builtin_call_is(expr->data.call.func->data.ident.name, "win/call")) {
                const char *builtin_name = expr->data.call.func->data.ident.name;
                return mc_emit_win_indirect_call(
                    ctx, expr, mc_builtin_call_result_class(builtin_name, "win/call"));
            }
            if (expr->data.call.func && expr->data.call.func->type == AST_IDENT &&
                expr->data.call.func->data.ident.name &&
                mc_builtin_call_is(expr->data.call.func->data.ident.name, "darwin/call")) {
                mc_error(ctx, expr,
                         "`darwin/call` is the AAPCS64 C ABI and is only available on "
                         "the macOS arm64 target");
                return -1;
            }
            if (expr->data.call.func && expr->data.call.func->type == AST_ACCESS &&
                expr->data.call.func->data.access.member &&
                expr->data.call.func->data.access.object) {
                const char *member = expr->data.call.func->data.access.member;
                const char *obj_name = NULL;
                char obj_name_buf[256];
                McSymbol *port_sym = NULL;
                if (mc_build_access_path(expr->data.call.func->data.access.object, obj_name_buf, sizeof(obj_name_buf)) == 0) {
                    obj_name = obj_name_buf;
                } else if (expr->data.call.func->data.access.object->type == AST_IDENT) {
                    obj_name = expr->data.call.func->data.access.object->data.ident.name;
                }
                port_sym = obj_name ? mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, obj_name) : NULL;

                /* 端口号也可以直接写成**类型转换**：`0x21 as port<UInt8>\read()`。
                 * Entry.ae 的 PIC 掩码读写正是这一形式。原实现只认"标识符 → const port"，
                 * 于是这类调用既不匹配 in/out 特例、又落到通用调用路径，被静默编成
                 * `call rel32=0`（R-33）。这里把类型转换形式也解成端口号，
                 * 使两种写法生成同一条 in/out 指令。 */
                {
                    uint64_t port_cast = 0;
                    if (!port_sym &&
                        expr->data.call.func->data.access.object->type == AST_TYPECAST &&
                        mc_eval_const_expr(ctx, expr->data.call.func->data.access.object, &port_cast) == 0) {
                        if (member && strstr(member, "read") != NULL) {
                            uint64_t port = port_cast;
                            if (port <= 0xFF) {
                                if (mc_emit_u8(&ctx->code, 0xE4) != 0) return -1; /* in al, imm8 */
                                if (mc_emit_u8(&ctx->code, (uint8_t)port) != 0) return -1;
                            } else {
                                if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* mov dx, imm16 */
                                if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
                                if (mc_emit_u16(&ctx->code, (uint16_t)port) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1; /* in al, dx */
                            }
                            if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1; /* movzx eax, al */
                            if (mc_emit_u8(&ctx->code, 0xB6) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                            return 0;
                        }
                        if (member && strstr(member, "write") != NULL) {
                            uint64_t port = port_cast;
                            if (expr->data.call.arg_count < 1 || !expr->data.call.args || !expr->data.call.args[0]) {
                                return -1;
                            }
                            if (mc_emit_expr(ctx, expr->data.call.args[0]) != 0) return -1; /* value -> RAX/AL */
                            if (port <= 0xFF) {
                                if (mc_emit_u8(&ctx->code, 0xE6) != 0) return -1; /* out imm8, al */
                                if (mc_emit_u8(&ctx->code, (uint8_t)port) != 0) return -1;
                            } else {
                                if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* mov dx, imm16 */
                                if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
                                if (mc_emit_u16(&ctx->code, (uint16_t)port) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1; /* out dx, al */
                            }
                            return 0;
                        }
                    }
                }
                if (obj_name && member &&
                    strcmp(obj_name, "hardware/state") == 0 &&
                    strstr(member, "snapshot") != NULL &&
                    expr->data.call.arg_count >= 1) {
                    return mc_emit_hw_state_snapshot(ctx, expr->data.call.args[0]);
                }
                if (member && strstr(member, "read") != NULL && port_sym && port_sym->kind == MC_SYM_CONST) {
                    uint64_t port = port_sym->const_value;
                    if (port <= 0xFF) {
                        if (mc_emit_u8(&ctx->code, 0xE4) != 0) return -1; /* in al, imm8 */
                        if (mc_emit_u8(&ctx->code, (uint8_t)port) != 0) return -1;
                    } else {
                        if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* mov dx, imm16 */
                        if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
                        if (mc_emit_u16(&ctx->code, (uint16_t)port) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1; /* in al, dx */
                    }
                    if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1; /* movzx eax, al */
                    if (mc_emit_u8(&ctx->code, 0xB6) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                    return 0;
                }
                if (member && strstr(member, "write") != NULL && port_sym && port_sym->kind == MC_SYM_CONST) {
                    uint64_t port = port_sym->const_value;
                    if (expr->data.call.arg_count < 1 || !expr->data.call.args || !expr->data.call.args[0]) {
                        return -1;
                    }
                    if (mc_emit_expr(ctx, expr->data.call.args[0]) != 0) return -1; /* value -> RAX/AL */
                    if (port <= 0xFF) {
                        if (mc_emit_u8(&ctx->code, 0xE6) != 0) return -1; /* out imm8, al */
                        if (mc_emit_u8(&ctx->code, (uint8_t)port) != 0) return -1;
                    } else {
                        if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* mov dx, imm16 */
                        if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
                        if (mc_emit_u16(&ctx->code, (uint16_t)port) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1; /* out dx, al */
                    }
                    return 0;
                }

                if (member && strncmp(member, "vector/read", 11) == 0 && expr->data.call.arg_count == 1) {
                    McSymbol *obj_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj_name);
                    if (obj_sym && mc_symbol_pointer_base_to_rax(ctx, obj_sym) == 0) {
                        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
                        if (mc_emit_expr(ctx, expr->data.call.args[0]) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; /* add rax, rcx */
                        return 0;
                    }
                }

                if (member && strncmp(member, "vector/write", 12) == 0 && expr->data.call.arg_count == 2) {
                    McSymbol *obj_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj_name);
                    ASTNode *val = expr->data.call.args[0];
                    ASTNode *off = expr->data.call.args[1];
                    int vec_reg_id = -1;
                    if (!obj_sym) return -1;
                    if (val && val->type == AST_IDENT) {
                        McSymbol *vsym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, val->data.ident.name);
                        if (vsym && vsym->kind == MC_SYM_VEC_ALIAS) vec_reg_id = vsym->vec_reg_id;
                    }
                    if (vec_reg_id < 0 || vec_reg_id > 7) return -1;
                    if (mc_symbol_pointer_base_to_rax(ctx, obj_sym) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
                    if (mc_emit_expr(ctx, off) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
                    return mc_emit_vmovdqu_ymm_to_rax(ctx, vec_reg_id);
                }

                if (member && strncmp(member, "vector/stream", 13) == 0 && expr->data.call.arg_count == 2) {
                    McSymbol *obj_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj_name);
                    ASTNode *val = expr->data.call.args[0];
                    ASTNode *off = expr->data.call.args[1];
                    int vec_reg_id = -1;
                    if (!obj_sym) return -1;
                    if (val && val->type == AST_IDENT) {
                        McSymbol *vsym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, val->data.ident.name);
                        if (vsym && vsym->kind == MC_SYM_VEC_ALIAS) vec_reg_id = vsym->vec_reg_id;
                    }
                    if (vec_reg_id < 0 || vec_reg_id > 7) return -1;
                    if (mc_symbol_pointer_base_to_rax(ctx, obj_sym) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
                    if (mc_emit_expr(ctx, off) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
                    return mc_emit_vmovntdq_ymm_to_rax(ctx, vec_reg_id);
                }
            }

            if (expr->data.call.func &&
                (expr->data.call.func->type == AST_IDENT || expr->data.call.func->type == AST_ACCESS) &&
                expr->data.call.arg_count >= 2 &&
                (expr->data.call.arg_count % 2) == 0) {
                const char *type_name = NULL;
                char full_type_name[256];
                if (expr->data.call.func->type == AST_IDENT) {
                    type_name = expr->data.call.func->data.ident.name;
                } else if (expr->data.call.func->type == AST_ACCESS &&
                           expr->data.call.func->data.access.object &&
                           expr->data.call.func->data.access.object->type == AST_IDENT &&
                           expr->data.call.func->data.access.member) {
                    snprintf(full_type_name, sizeof(full_type_name), "%s/%s", expr->data.call.func->data.access.object->data.ident.name, expr->data.call.func->data.access.member);
                    type_name = full_type_name;
                }
                if (type_name && strcmp(type_name, "CPUID/Features") == 0) {
                    int k;
                    for (k = 0; k + 1 < expr->data.call.arg_count; k += 2) {
                        ASTNode *fname = expr->data.call.args[k];
                        ASTNode *fval = expr->data.call.args[k + 1];
                        if (!fname || fname->type != AST_IDENT || !fval) continue;
                        if (mc_emit_expr(ctx, fval) != 0) return -1;
                        if (strcmp(fname->data.ident.name, "eax") == 0) {
                            if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
                        } else if (strcmp(fname->data.ident.name, "ebx") == 0) {
                            if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC3) != 0) return -1;
                        } else if (strcmp(fname->data.ident.name, "ecx") == 0) {
                            if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
                        } else if (strcmp(fname->data.ident.name, "edx") == 0) {
                            if (mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1;
                        }
                    }
                    return 0;
                }
            }

            if (expr->data.call.func && expr->data.call.func->type == AST_IDENT && expr->data.call.func->data.ident.name) {
                const char *callee_name = expr->data.call.func->data.ident.name;
                if (strcmp(callee_name, "cast") == 0 || strcmp(callee_name, "ptr") == 0 ||
                    strncmp(callee_name, "cast<", 5) == 0 || strncmp(callee_name, "ptr<", 4) == 0) {
                    if (expr->data.call.arg_count >= 1 && expr->data.call.args && expr->data.call.args[0]) {
                        return mc_emit_expr(ctx, expr->data.call.args[0]);
                    }
                    return mc_emit_mov_acc_imm(ctx, 0);
                }
                if (ctx->target_format == FORMAT_EXE) {
                    const ExeHostCallSpec *host_call = mc_find_exe_host_call(ctx, callee_name);
                    if (host_call) {
                        if (expr->data.call.arg_count < host_call->min_args ||
                            expr->data.call.arg_count > host_call->max_args) {
                            return -1;
                        }
                        if (host_call->dynamic_resolution) {
                            return mc_emit_dynamic_win_host_call(ctx,
                                                                 host_call->dll_name,
                                                                 host_call->host_name,
                                                                 expr,
                                                                 host_call->implicit_current_process &&
                                                                 expr->data.call.arg_count == 1);
                        }
                        return mc_emit_exe_host_call(ctx,
                                                     host_call->iat_marker,
                                                     expr,
                                                     host_call->implicit_current_process &&
                                                     expr->data.call.arg_count == 1);
                    }
                }
                /* 修复：编译期计算 sizeof(Type) 的实际物理字节数 */
                if (strcmp(callee_name, "sizeof") == 0) {
                    uint32_t type_sz = 8;
                    if (expr->data.call.arg_count >= 1 && expr->data.call.args && expr->data.call.args[0]) {
                        ASTNode *targ = expr->data.call.args[0];
                        if (targ->type == AST_TYPE && targ->data.type.name) {
                            type_sz = mc_type_size_from_name(ctx, targ->data.type.name);
                        }
                    }
                    /* 极其关键：将真正的字节数 (如 48) 载入 RAX，不再输出 0 */
                    return mc_emit_mov_acc_imm(ctx, (int64_t)type_sz);
                }
                if (ctx->target_format == FORMAT_WSYS) {
                    const ExeHostCallSpec *host_call = mc_find_wsys_host_call(ctx, callee_name);
                    if (host_call) {
                        if (expr->data.call.arg_count < host_call->min_args ||
                            expr->data.call.arg_count > host_call->max_args) {
                            return -1;
                        }
                        
                        /* 拦截一切未知 Sys 标记，触发内核驱动模式的内联万能动态解析 */
                        if (host_call->dynamic_resolution) {
                            return mc_emit_dynamic_sys_host_call(ctx, host_call->host_name, expr);
                        }
                        
                        if (mc_is_aarch64(ctx)) {
                            return mc_emit_exe_host_call_a64(ctx,
                                                             host_call->iat_marker,
                                                             expr);
                        }
                        return mc_emit_exe_host_call(ctx,
                                                     host_call->iat_marker,
                                                     expr,
                                                     0);
                    }
                }
                if (strcmp(callee_name, "print") == 0) {
                    McPrintArgs pargs; McPrintMode mode = mc_select_print_mode(ctx); int p;
                    if (mc_collect_print_args(expr, &pargs) != 0) return -1;
                    for (p = 0; p < pargs.positional_count; p++) {
                        if (mc_emit_print_arg(ctx, mode, pargs.positional[p]) != 0) return -1;
                        if (p + 1 < pargs.positional_count) {
                            if (pargs.sep_expr) { if (mc_emit_print_arg(ctx, mode, pargs.sep_expr) != 0) return -1; }
                            else { if (mc_emit_print_text(ctx, mode, " ") != 0) return -1; }
                        }
                    }
                    if (pargs.end_expr) { if (mc_emit_print_arg(ctx, mode, pargs.end_expr) != 0) return -1; }
                    else { if (mc_emit_print_text(ctx, mode, "\n") != 0) return -1; }
                    return 0;
                }
                if (strcmp(callee_name, "comp") == 0) {
                    ASTNode *arg0; char tmp[128];
                    if (ctx->target_format != 8) return -1;
                    if (expr->data.call.arg_count != 1 || !expr->data.call.args || !expr->data.call.args[0]) return -1;
                    arg0 = expr->data.call.args[0];
                    if (mc_ast_literal_is_string(arg0)) {
                        const char *s = arg0->data.literal.value.str_value;
                        return mc_emit_comp_bytes_immediate(ctx, (const uint8_t *)s, strlen(s));
                    }
                    if (arg0->type == AST_LITERAL && arg0->data.literal.is_float) {
                        snprintf(tmp, sizeof(tmp), "%g", arg0->data.literal.value.float_value);
                        return mc_emit_comp_bytes_immediate(ctx, (const uint8_t *)tmp, strlen(tmp));
                    }
                    if (arg0->type == AST_LITERAL && !arg0->data.literal.is_string) {
                        snprintf(tmp, sizeof(tmp), "%lld", (long long)arg0->data.literal.value.int_value);
                        return mc_emit_comp_bytes_immediate(ctx, (const uint8_t *)tmp, strlen(tmp));
                    }
                    return -1;
                }
                if (strcmp(callee_name, "vga/font/write8x16") == 0) {
                    uint64_t imm; uint8_t a[9]; int k;
                    if (ctx->target_format != 8 || ctx->machine_bits != 16) return -1;
                    if (expr->data.call.arg_count != 9 || !expr->data.call.args) return -1;
                    for (k = 0; k < 9; k++) {
                        if (!expr->data.call.args[k]) return -1;
                        if (mc_eval_const_expr(ctx, expr->data.call.args[k], &imm) != 0) return -1;
                        if (imm > 0xFFu) return -1;
                        a[k] = (uint8_t)imm;
                    }
                    return mc_emit_vga_font_write8x16(ctx, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
                }
            }

            /* E-0.1/E-0.2: a call whose callee names an EightCC intent is an ICC
             * call (RAX <- immediate, RDI/RSI/RDX <- args, 6-byte slot). */
            {
                int icc = mc_try_emit_icc_call(ctx, expr);
                if (icc > 0) return 0;
                if (icc < 0) return -1;
            }

            /* Windows x64 DLL imports use the Microsoft ABI and a 6-byte
             * `FF 15 [rip+disp32]` call site.  Decide this BEFORE arguments are
             * emitted, because the register assignment and stack layout differ
             * from the SysV generic path below. */
            if (expr->data.call.func && expr->data.call.func->type == AST_IDENT &&
                expr->data.call.func->data.ident.name) {
                const char *pe_dll = NULL;
                const char *pe_symbol = NULL;
                if (mc_pe_import_target(ctx, expr->data.call.func->data.ident.name,
                                        &pe_dll, &pe_symbol)) {
                    return mc_emit_pe_import_call(ctx, expr, pe_dll, pe_symbol);
                }
            }

            /* --- 修复点：通用函数调用逻辑开始 --- */
            max_reg_args = (ctx->machine_bits == 64) ? 6 : 0;
            {
                int total_args = expr->data.call.arg_count;
                int stack_args = (ctx->machine_bits == 64) ? ((total_args > max_reg_args) ? (total_args - max_reg_args) : 0) : total_args;
                int padding_bytes = 0;
                
                if (ctx->machine_bits == 64) {
                    padding_bytes = (stack_args & 1) ? 8 : 0;
                }

                if (padding_bytes > 0) {
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x83) != 0 ||
                        mc_emit_u8(&ctx->code, 0xEC) != 0 || mc_emit_u8(&ctx->code, (uint8_t)padding_bytes) != 0) return -1;
                }

                /* 1. 无论是多少个参数，全部先压入栈中 (从右往左) */
                {
                    const McFuncSig *csig =
                        (expr->data.call.func && expr->data.call.func->type == AST_IDENT)
                            ? mc_find_func_sig(ctx, expr->data.call.func->data.ident.name)
                            : NULL;
                    for (i = total_args - 1; i >= 0; i--) {
                        if (mc_emit_expr(ctx, expr->data.call.args[i]) != 0) return -1;
                        if (csig && i < csig->param_count &&
                            mc_emit_coerce_acc_to_type(ctx,
                                                       mc_expr_scalar_class(ctx, expr->data.call.args[i]),
                                                       csig->param_types[i]) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* push rax */
                    }
                }

                /* 2. 在 64 位模式下，将栈顶的前 6 个参数弹出到寄存器中 */
                if (ctx->machine_bits == 64) {
                    int regs_to_pop = (total_args < max_reg_args) ? total_args : max_reg_args;
                    for (i = 0; i < regs_to_pop; i++) {
                        if (mc_emit_pop_argreg(ctx, i) != 0) return -1;
                    }
                }

                if (expr->data.call.func && expr->data.call.func->type == AST_IDENT) {
                    if (mc_emit_call_target(ctx, expr->data.call.func->data.ident.name) != 0) return -1;
                    
                    /* 3. 清理超出的参数：
                       64位：清理第 7 个及以后的参数。
                       16/32位：清理全部参数。 */
                    int bytes_to_clean = stack_args * mc_word_bytes(ctx) + padding_bytes;

                    if (bytes_to_clean > 0) {
                        if (ctx->machine_bits == 16) {
                            if (mc_emit_u8(&ctx->code, 0x81) != 0 || mc_emit_u8(&ctx->code, 0xC4) != 0) return -1;
                            if (mc_emit_u16(&ctx->code, (uint16_t)bytes_to_clean) != 0) return -1;
                        } else if (ctx->machine_bits == 32) {
                            if (mc_emit_u8(&ctx->code, 0x81) != 0 || mc_emit_u8(&ctx->code, 0xC4) != 0) return -1;
                            if (mc_emit_u32(&ctx->code, (uint32_t)bytes_to_clean) != 0) return -1;
                        } else {
                            if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x81) != 0 || mc_emit_u8(&ctx->code, 0xC4) != 0) return -1;
                            if (mc_emit_u32(&ctx->code, (uint32_t)bytes_to_clean) != 0) return -1;
                        }
                    }
                    return 0;
                }
            }
            return mc_emit_mov_acc_imm(ctx, 0);
        case AST_HW_ISA_CALL: {
            /* 硬件层 ISA 直通调用 - 作为表达式被处理 */
            if (!ctx->in_hardware_block) {
                mc_error(ctx, expr,
                         "'hardware\\isa\\...' is only valid inside a hardware { } block");
                return -1;
            }

            if (expr->data.hw_isa_call.isa_operation &&
                mc_emit_hw_isa_param_call(ctx,
                                          expr->data.hw_isa_call.isa_operation,
                                          expr->data.hw_isa_call.operands,
                                          expr->data.hw_isa_call.operand_count) == 0) {
                return 0;
            }

            /* lgdt/lidt 需要内存操作数。约定：先将操作数地址计算到 RAX，再发射 [RAX] 形式。 */
            if (expr->data.hw_isa_call.isa_operation &&
                strcmp(expr->data.hw_isa_call.isa_operation, "goto") == 0) {
                if (expr->data.hw_isa_call.operand_count < 1 ||
                    !expr->data.hw_isa_call.operands ||
                    !expr->data.hw_isa_call.operands[0]) {
                    return -1;
                }
                if (mc_emit_expr(ctx, expr->data.hw_isa_call.operands[0]) != 0) return -1;
                if (ctx->pending_cs_valid) {
                    if (mc_emit_u8(&ctx->code, 0xB9) != 0) return -1; /* mov ecx, imm32 */
                    if (mc_emit_u32(&ctx->code, (uint32_t)ctx->pending_cs_selector) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x51) != 0) return -1; /* push rcx (selector) */
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* push rax (target RIP) */
                    if (ctx->machine_bits == 64) {
                        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W prefix for 64-bit RETFQ */
                    }
                    if (mc_emit_u8(&ctx->code, 0xCB) != 0) return -1; /* retf / retfq */
                    ctx->pending_cs_valid = 0;
                } else {
                    if (mc_emit_u8(&ctx->code, 0xFF) != 0) return -1; /* jmp rax */
                    if (mc_emit_u8(&ctx->code, 0xE0) != 0) return -1;
                }
                return 0;
            }

            /* lgdt/lidt 需要内存操作数。约定：先将操作数地址计算到 RAX，再发射 [RAX] 形式。 */
            if (expr->data.hw_isa_call.isa_operation &&
                (strcmp(expr->data.hw_isa_call.isa_operation, "lgdt") == 0 ||
                 strcmp(expr->data.hw_isa_call.isa_operation, "lidt") == 0)) {
                if (expr->data.hw_isa_call.operand_count < 1 ||
                    !expr->data.hw_isa_call.operands ||
                    !expr->data.hw_isa_call.operands[0]) {
                    return -1;
                }
                if (mc_emit_expr(ctx, expr->data.hw_isa_call.operands[0]) != 0) {
                    return -1;
                }
                if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x01) != 0) return -1;
                if (mc_emit_u8(&ctx->code,
                               strcmp(expr->data.hw_isa_call.isa_operation, "lgdt") == 0 ? 0x10 : 0x18) != 0) {
                    return -1;
                }
                return 0;
            }
            
            /* 生成操作码（如果尚未生成） */
            if (expr->data.hw_isa_call.opcode_length == 0 && expr->data.hw_isa_call.isa_operation) {
                uint8_t temp_opcodes[16];
                int isa_opcode_len = hw_generate_isa_opcode(expr->data.hw_isa_call.isa_operation, temp_opcodes);
                
                if (isa_opcode_len > 0 && isa_opcode_len <= 16) {
                    expr->data.hw_isa_call.opcode_length = isa_opcode_len;
                    for (int i = 0; i < isa_opcode_len; i++) {
                        expr->data.hw_isa_call.opcode_bytes[i] = temp_opcodes[i];
                    }
                } else if (isa_opcode_len < 0) {
                    return -1;  /* 未识别的 ISA 操作 */
                }
            }
            
            /* 输出操作码字节 */
            if (expr->data.hw_isa_call.opcode_length > 0 &&
                expr->data.hw_isa_call.opcode_length <= 16) {
                
                for (int i = 0; i < expr->data.hw_isa_call.opcode_length; i++) {
                    uint8_t byte = expr->data.hw_isa_call.opcode_bytes[i];
                    if (mc_emit_u8(&ctx->code, byte) != 0) {
                        return -1;
                    }
                }
            } else {
                return -1;  /* 无有效的操作码 */
            }
            
            return 0;
        }
        case AST_ACCESS: {
            char access_global_path[256];
            
            if (expr->data.access.object && expr->data.access.object->type == AST_IDENT) {
                McSymbol *sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, expr->data.access.object->data.ident.name);
                if (sym && sym->type_name && strcmp(sym->type_name, "pbit_block") == 0) {
                    if (strcmp(expr->data.access.member, "start") == 0) {
                        return mc_emit_load_acc_from_stack(ctx, sym->stack_offset);
                    } else if (strcmp(expr->data.access.member, "end") == 0) {
                        return mc_emit_load_acc_from_stack(ctx, sym->stack_offset + 8);
                    } else if (strcmp(expr->data.access.member, "size") == 0) {
                        return mc_emit_load_acc_from_stack(ctx, sym->stack_offset + 16);
                    }
                }
            }

            if (mc_build_access_path(expr, access_global_path, sizeof(access_global_path)) == 0) {
                McSymbol *gsym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, access_global_path);
                if (gsym && (gsym->kind == MC_SYM_GLOBAL || gsym->kind == MC_SYM_PULSE_MEM)) {
                    uint32_t width = mc_type_size_from_name(ctx, gsym->type_name);
                    if (width == 0 || width > 8) width = 8;
                    if (mc_emit_global_addr(ctx, gsym, 0) != 0) return -1;
                    return mc_emit_load_acc_from_rax_disp(ctx, 0, width);
                }
            }

            /* 硬件路径访问：CPU/Current\Control\CR0 级控制寄存器访问
               或其他硬件路径如 CPU/Flags\Value 等*/
            if (expr->data.access.member &&
                strcmp(expr->data.access.member, "[index]") == 0 &&
                expr->data.access.index_expr) {
                uint32_t elem_size = mc_access_index_elem_size(ctx, expr);
                if (mc_emit_indexed_address(ctx, expr) != 0) {
                    /* Unresolved indexed source (typically non-addressable global const);
                       preserve compilation by materializing zero. */
                    return mc_emit_mov_acc_imm(ctx, 0);
                }
                {
                    const char *etype = mc_access_runtime_type_name(ctx, expr);
                    if (mc_emit_load_acc_from_rax_disp(ctx, 0, elem_size) != 0) return -1;
                    if (mc_type_name_is_signed_int(etype))
                        return mc_emit_x86_extend_acc_for_type(ctx, etype, 1);
                    return 0;
                }
            }
            
            if (ctx->in_hardware_block && expr->data.access.member) {
                const char *member_path = expr->data.access.member;
                char full_path[256];
                int has_full_path = (mc_build_access_path(expr, full_path, sizeof(full_path)) == 0);
                uint8_t temp_opcodes[16];
                int opcode_len = 0;
                
                /* 识别控制寄存器访问：/Current\Control\CRx 模式 */
                if ((strstr(member_path, "Control") != NULL &&
                     (strstr(member_path, "CR") != NULL || strstr(member_path, "PTCR") != NULL)) ||
                    (has_full_path && (strstr(full_path, "CPU/Current/Control/CR") != NULL ||
                                       strstr(full_path, "CPU/Current/Control/PTCR") != NULL)) ||
                    strstr(member_path, "/Current") != NULL) {
                    
                    /* 提取寄存器名 (CR0, CR2, CR3/PTCR, CR4, CR8) */
                    if (strstr(member_path, "PTCR") != NULL ||
                        (has_full_path && strstr(full_path, "PTCR") != NULL)) {
                        opcode_len = hw_generate_control_reg_read("PTCR", temp_opcodes);
                        if (opcode_len > 0 && opcode_len <= 16) {
                            for (int i = 0; i < opcode_len; i++) {
                                if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                    return -1;
                                }
                            }
                            return 0;
                        }
                    }

                    const char *cr_pos = strstr(member_path, "CR");
                    if (cr_pos && (cr_pos[2] == '0' || cr_pos[2] == '2' || cr_pos[2] == '3' ||
                                   cr_pos[2] == '4' || cr_pos[2] == '8')) {
                        char cr_name[10];
                        snprintf(cr_name, sizeof(cr_name), "CR%c", cr_pos[2]);  /* CR0, CR2 etc */
                        
                        /* 生成 MOV RAX, CRx 指令 */
                        opcode_len = hw_generate_control_reg_read(cr_name, temp_opcodes);
                        
                        if (opcode_len > 0 && opcode_len <= 16) {
                            for (int i = 0; i < opcode_len; i++) {
                                if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                    return -1;
                                }
                            }
                            return 0;
                        }
                    }
                }
                /* 识别RFLAGS值访问：\Value 或 \Interrupt/Enable 模式 */
                else if (strstr(member_path, "\\Value") != NULL ||
                         (has_full_path && strstr(full_path, "CPU/Flags/Value") != NULL) ||
                         strstr(member_path, "Flags") != NULL ||
                         (has_full_path && strstr(full_path, "CPU/Flags/Interrupt/Enable") != NULL)) {
                    
                    if (strstr(member_path, "\\Value") != NULL ||
                        (has_full_path && strstr(full_path, "CPU/Flags/Value") != NULL)) {
                        /* 读取所有RFLAGS：PUSHFQ; POP RAX */
                        opcode_len = hw_generate_flag_read(temp_opcodes);
                        
                        if (opcode_len > 0 && opcode_len <= 16) {
                            for (int i = 0; i < opcode_len; i++) {
                                if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                    return -1;
                                }
                            }
                            return 0;
                        }
                    } else if (strstr(member_path, "Interrupt") != NULL ||
                               (has_full_path && strstr(full_path, "CPU/Flags/Interrupt/Enable") != NULL)) {
                        /* 中断标志读取 - 需要读RFLAGS并提取IF位 */
                        opcode_len = hw_generate_flag_read(temp_opcodes);
                        
                        if (opcode_len > 0 && opcode_len <= 16) {
                            for (int i = 0; i < opcode_len; i++) {
                                if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                    return -1;
                                }
                            }
                            /* 提取IF位 (位9)：SHR RAX, 9; AND RAX, 1 */
                            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0xC1) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0xE8) != 0) return -1;  /* shr rax */
                            if (mc_emit_u8(&ctx->code, 9) != 0) return -1;      /* imm8 = 9 */
                            
                            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0x83) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0xE0) != 0) return -1;  /* and rax */
                            if (mc_emit_u8(&ctx->code, 1) != 0) return -1;      /* imm8 = 1 */
                            
                            return 0;
                        }
                    }
                }
                /* 识别MSR访问：/MSR\ 模式 */
                else if (strstr(member_path, "/MSR\\") != NULL) {
                    /* MSR访问需要先设置ECX为MSR索引，然后RDMSR */
                    /* 这通常在赋值或单独的语句中处理，这里只是读取 */
                    opcode_len = hw_generate_rdmsr(temp_opcodes);
                    
                    if (opcode_len > 0 && opcode_len <= 16) {
                        for (int i = 0; i < opcode_len; i++) {
                            if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                return -1;
                            }
                        }
                        return 0;
                    }
                }
            }
            
            /* 通用 ptr/view 字段访问：obj\field */
            {
                const char *field_type = NULL;
                uint32_t field_size = 0;
                
                // 尝试寻址
                if (mc_emit_address_of_access(ctx, expr, &field_type, &field_size) == 0) {
                    if (mc_emit_load_acc_from_rax_disp(ctx, 0, field_size) != 0) return -1;
                    if (mc_type_name_is_signed_int(field_type))
                        return mc_emit_x86_extend_acc_for_type(ctx, field_type, 1);
                    return 0;
                }
                
                /* SD-3 (must not be silent): this site used to print to stderr and
                 * then `return mc_emit_mov_acc_imm(ctx, 0)` -- i.e. a field access
                 * that could not be addressed became the *value 0* and the compile
                 * still exited 0.  A field access that cannot be addressed is a hard
                 * error; the precise reason (if any) is already in ctx->err. */
                if (ctx->err[0] == '\0') {
                    mc_error(ctx, expr,
                             "Cannot resolve field access '%s' (SD-3: the base is not a "
                             "pointer to a struct with a known layout)",
                             expr->data.access.member ? expr->data.access.member : "unknown");
                }
                return -1;
            }
            return mc_emit_mov_acc_imm(ctx, 0);
        }
        }
        case AST_MATCH_STMT:
            mc_error(ctx, expr,
                     "'match' is a statement, not an expression; assign/print inside "
                     "each arm instead");
            return -1;
        default:
            return mc_emit_mov_acc_imm(ctx, 0);
    }
}

static int mc_emit_stmt_inner(McCtx *ctx, ASTNode *stmt);

/* R-47: a live `reg<"rax">` binding must survive a statement.
 *
 * RAX is the code generator's accumulator: every right-hand side is evaluated
 * into it, and every lvalue store also uses it as the destination-address
 * register. `var v: reg<"rax", UInt64>` aliases the *physical* RAX, so without
 * protection the binding was already destroyed by the time a later
 * `g/struct\field = v` read (`mov rax, rax`) ran, and the program stored whatever
 * RAX happened to hold -- in AethelOS the destination address of the previous
 * store, i.e. a kernel address (R-39/R-47).
 *
 * Wrap every assignment that does NOT target the RAX binding itself in
 * `push rax` / `pop rax`. An assignment to `reg<"rax">` is excluded because there
 * the write *is* the update of the binding. The guard lives at statement level
 * rather than in the store helper because inside `hardware { }` blocks the
 * right-hand side is evaluated before the store is classified, and because every
 * early return of those hardware-write paths has to be covered.
 */
static int mc_assignment_targets_reg_binding(McCtx *ctx, const ASTNode *stmt) {
    const char *left_name;
    char reg_name[64];
    McSymbol *sym;
    int target_id = -1;
    if (!ctx || !stmt || stmt->type != AST_ASSIGNMENT || !stmt->data.assignment.left) return 0;
    if (stmt->data.assignment.left->type != AST_IDENT) return 0;
    left_name = stmt->data.assignment.left->data.ident.name;
    if (!left_name) return 0;
    sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, left_name);
    if (sym) {
        if (sym->kind != MC_SYM_REG_ALIAS) return 0;
        target_id = sym->reg_id;
    } else if (mc_parse_reg_pseudo_any(left_name, reg_name, sizeof(reg_name)) == 0) {
        target_id = mc_reg_id_from_name(reg_name);
    } else {
        target_id = mc_reg_id_from_name(left_name);
    }
    /* Skip the guard whenever the assignment writes a physical register:
     *   * `reg<"rax"> = ...` IS the update of the RAX binding, so a pop would
     *     undo the write;
     *   * `reg<"rsp"> = ...` moves the stack pointer itself, so a push/pop pair
     *     around it would land the pop on the new stack (R-52);
     *   * for every other `reg<"X"> = expr` the R-41 accumulator guard already
     *     emits exactly this push rax / pop rax around the expression. */
    return target_id >= 0;
}

static int mc_emit_stmt(McCtx *ctx, ASTNode *stmt) {
    int guard_rax;
    if (!ctx || !stmt) return 0;
    guard_rax = (stmt->type == AST_ASSIGNMENT) && mc_is_x64(ctx) &&
                mc_reg_is_bound(ctx, 0 /*rax*/) &&
                !mc_assignment_targets_reg_binding(ctx, stmt);
    if (!guard_rax) return mc_emit_stmt_inner(ctx, stmt);
    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;   /* push rax: protect the binding */
    if (mc_emit_stmt_inner(ctx, stmt) != 0) return -1;
    return mc_emit_u8(&ctx->code, 0x58);                /* pop rax */
}

static int mc_emit_stmt_inner(McCtx *ctx, ASTNode *stmt) {
    int l_else, l_end, l_loop, l_break;
    int i;
    if (!ctx || !stmt) return 0;
    if (mc_is_aarch64(ctx)) return mc_emit_stmt_a64(ctx, stmt);
    switch (stmt->type) {
        case AST_PBIT_DECL: {
            const char *name = stmt->data.pbit_decl.name;
            McSymbol *sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
            if (!sym) return -1;

            if (stmt->data.pbit_decl.is_block) {
                if (stmt->data.pbit_decl.end_expr != NULL) {
                    /* 处理字面量声明 [start ' end] */
                    if (mc_emit_expr(ctx, stmt->data.pbit_decl.start_expr) != 0) return -1;
                    if (mc_emit_store_acc_to_base_disp_width(ctx, 5, sym->stack_offset, 8) != 0) return -1;
                    if (mc_emit_expr(ctx, stmt->data.pbit_decl.end_expr) != 0) return -1;
                    if (mc_emit_store_acc_to_base_disp_width(ctx, 5, sym->stack_offset + 8, 8) != 0) return -1;

                    /* 计算并存储 size = end - start + 1 */
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push rax(end)
                    if (mc_emit_load_acc_from_stack(ctx, sym->stack_offset) != 0) return -1; // rax = start
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx(end)
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x29) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; // sub rcx, rax
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; // inc rcx
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; // mov rax, rcx
                    if (mc_emit_store_acc_to_base_disp_width(ctx, 5, sym->stack_offset + 16, 8) != 0) return -1;
                } else {
                    /* 工业级处理：从切片表达式初始化块量 */
                    ASTNode *expr = stmt->data.pbit_decl.start_expr;
                    if (expr->type == AST_PBIT_SLICE) {
                        /* 1. 计算切片起始点并存储到 \start */
                        if (mc_emit_expr(ctx, expr) != 0) return -1; // pbit_slice 表达式结果就是计算后的起始地址
                        if (mc_emit_store_acc_to_base_disp_width(ctx, 5, sym->stack_offset, 8) != 0) return -1;

                        /* 2. 计算切片大小并存储到 \size */
                        McSymbol *obj_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, expr->data.pbit_slice.object->data.ident.name);
                        if (mc_emit_expr(ctx, expr->data.pbit_slice.end_offset) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push end_off
                        if (mc_emit_expr(ctx, expr->data.pbit_slice.start_offset) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (end_off)
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x29) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; // sub rcx, rax
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; // inc rcx
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; // mov rax, rcx
                        if (mc_emit_store_acc_to_base_disp_width(ctx, 5, sym->stack_offset + 16, 8) != 0) return -1;

                        /* 3. 计算 \end = start + size - 1 */
                        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push size
                        if (mc_emit_load_acc_from_stack(ctx, sym->stack_offset) != 0) return -1; // rax = start
                        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (size)
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; // add rax, rcx
                        if (mc_emit_u8(&ctx->code, 0x48) || mc_emit_u8(&ctx->code, 0xFF) || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; // dec rax
                        if (mc_emit_store_acc_to_base_disp_width(ctx, 5, sym->stack_offset + 8, 8) != 0) return -1;
                    }
                }
            }
            return 0;
        }
        case AST_RETURN_STMT:
            if (stmt->data.return_stmt.value) {
                if (mc_emit_expr(ctx, stmt->data.return_stmt.value) != 0) return -1;
            } else {
                if (mc_emit_mov_acc_imm(ctx, 0) != 0) return -1;
            }
            if (stmt->data.return_stmt.value &&
                mc_emit_coerce_acc_to_type(ctx,
                                           mc_expr_scalar_class(ctx, stmt->data.return_stmt.value),
                                           ctx->current_func_return_type) != 0) return -1;
            /* SD-1: hand back exactly the declared width, never a neighbour's
             * bytes.  A no-op for 64-bit returns and for AArch64 (see
             * mc_emit_truncate_acc_to_type). */
            if (mc_emit_truncate_acc_to_type(ctx, ctx->current_func_return_type) != 0) return -1;
            ctx->has_explicit_return = 1;
            return mc_emit_epilogue(ctx);
        case AST_EXPR_STMT:
            return mc_emit_expr(ctx, stmt->data.assignment.left);
        case AST_VAR_DECL: {
            const char *name = stmt->data.var_decl.name;
            const char *type_name = (stmt->data.var_decl.type && stmt->data.var_decl.type->data.type.name)
                                        ? stmt->data.var_decl.type->data.type.name
                                        : NULL;
            int is_reg_alias = 0;
            int reg_id = -1;
            int vec_reg_id = -1;
            McSymbol sym;
            char reg_name[64];
            const char *inferred_type = type_name;
            uint32_t slot_size;

            if (!name) return 0;
            if (!inferred_type && stmt->data.var_decl.init) {
                if (stmt->data.var_decl.init->type == AST_TYPECAST &&
                    stmt->data.var_decl.init->data.typecast.target_type &&
                    stmt->data.var_decl.init->data.typecast.target_type->type == AST_TYPE) {
                    inferred_type = stmt->data.var_decl.init->data.typecast.target_type->data.type.name;
                } else if (stmt->data.var_decl.init->type == AST_CALL &&
                           stmt->data.var_decl.init->data.call.func &&
                           stmt->data.var_decl.init->data.call.func->type == AST_IDENT) {
                    {
                        /* The declared type of `var x = f()` is f's return type --
                         * not f's own name.  Using the name made every inferred
                         * local from a call untyped (the old print() fallback
                         * even documented "types that became a function name"). */
                        const McFuncSig *vsig =
                            mc_find_func_sig(ctx, stmt->data.var_decl.init->data.call.func->data.ident.name);
                        inferred_type = (vsig && vsig->return_type)
                                            ? vsig->return_type
                                            : stmt->data.var_decl.init->data.call.func->data.ident.name;
                    }
                } else if (stmt->data.var_decl.init->type == AST_REFERENCE) {
                    /* SD-3: keep the type of `&x` (local OR global).  Losing it
                     * made `p\field` take the silent offset-0 path. */
                    const char *pt = mc_reference_type_name(ctx, stmt->data.var_decl.init);
                    if (pt) inferred_type = pt;
                } else if (stmt->data.var_decl.init->type == AST_ACCESS) {
                    inferred_type = mc_access_runtime_type_name(ctx, stmt->data.var_decl.init);
                }
            }
            memset(&sym, 0, sizeof(sym));
            sym.name = (char *)name;
            sym.type_name = (char *)inferred_type;

            if (inferred_type && strncmp(inferred_type, "reg<", 4) == 0) {
                const char *lt = inferred_type + 4;
                const char *gt = strchr(lt, '>');
                const char *comma = strchr(lt, ',');
                const char *end = (comma && comma < gt) ? comma : gt;
                size_t len = (end && end > lt) ? (size_t)(end - lt) : 0;
                if (len > 0 && len < sizeof(reg_name)) {
                    memcpy(reg_name, lt, len);
                    reg_name[len] = '\0';
                    if (reg_name[0] == '"' && len >= 2 && reg_name[len - 1] == '"') {
                        memmove(reg_name, reg_name + 1, len - 2);
                        reg_name[len - 2] = '\0';
                    }
                    if (strcmp(reg_name, "cs") == 0) {
                        if (stmt->data.var_decl.init &&
                            stmt->data.var_decl.init->type == AST_LITERAL &&
                            !stmt->data.var_decl.init->data.literal.is_float) {
                            ctx->pending_cs_selector = (uint16_t)(stmt->data.var_decl.init->data.literal.value.int_value & 0xFFFFu);
                            ctx->pending_cs_valid = 1;
                        } else {
                            ctx->pending_cs_valid = 0;
                        }
                        return 0;
                    }
                    reg_id = mc_reg_id_from_name(reg_name);
                    if (reg_id >= 0) {
                        is_reg_alias = 1;
                    } else {
                        vec_reg_id = mc_vec_reg_id_from_name(reg_name);
                        if (vec_reg_id >= 0) is_reg_alias = 1;
                    }
                }
            }

            if (is_reg_alias) {
                if (reg_id >= 0) {
                    sym.kind = MC_SYM_REG_ALIAS;
                    sym.reg_id = reg_id;
                    /* R-47: X is now a live alias of physical register X. */
                    mc_note_reg_binding(ctx, reg_id);
                } else {
                    sym.kind = MC_SYM_VEC_ALIAS;
                    sym.vec_reg_id = vec_reg_id;
                }
                if (!mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name)) {
                    if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
                }
                if (stmt->data.var_decl.init) {
                    /* R-41: reg<"X"> 初始化不得静默毁掉 RAX（见 mc_emit_preserve_acc_begin）。 */
                    if (mc_emit_preserve_acc_begin(ctx, reg_id) != 0) return -1;
                    if (mc_emit_expr(ctx, stmt->data.var_decl.init) != 0) return -1;
                    if (reg_id >= 0 && mc_emit_mov_reg_id_from_acc(ctx, reg_id) != 0) return -1;
                    if (mc_emit_preserve_acc_end(ctx, reg_id) != 0) return -1;
                }
                return 0;
            }

            /* 普通局部变量分配在栈上 */
            if (!mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name)) {
                slot_size = mc_local_slot_size(ctx, inferred_type);
                if (slot_size == 0) return -1;   /* CR-1: rejected array length (mc_error set) */
                ctx->stack_allocated += (int)slot_size;
                sym.kind = MC_SYM_STACK;
                sym.stack_offset = -ctx->stack_allocated;
                if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
            }

            if (stmt->data.var_decl.init) {
                McSymbol *existing = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, name);
                McStructInfo *st = NULL;
                if (!existing || existing->kind != MC_SYM_STACK) return -1;
                
                if (mc_is_struct_init_call(ctx, stmt->data.var_decl.init, &st)) {
                    ASTNode *call = stmt->data.var_decl.init;
                    int j;
                    for (j = 0; j + 1 < call->data.call.arg_count; j += 2) {
                        ASTNode *fname_node = call->data.call.args[j];
                        ASTNode *fval_node = call->data.call.args[j+1];
                        if (fname_node->type == AST_IDENT) {
                            McStructField *field = mc_find_struct_field(st, fname_node->data.ident.name);
                            if (field) {
                                uint32_t width = field->size > 0 ? field->size : 8;
                                if (width > 8) width = 8;
                                if (mc_emit_expr(ctx, fval_node) != 0) return -1;
                                if (mc_emit_store_acc_to_base_disp_width(ctx, 5, existing->stack_offset + field->offset, width) != 0) return -1;
                            }
                        }
                    }
                    return 0;
                }
                
                if (mc_emit_expr(ctx, stmt->data.var_decl.init) != 0) return -1;
                if (mc_emit_coerce_acc_to_type(ctx,
                                               mc_expr_scalar_class(ctx, stmt->data.var_decl.init),
                                               existing->type_name) != 0) return -1;
                if (mc_emit_store_acc_to_stack(ctx, existing->stack_offset) != 0) return -1;
            }
            return 0;
        }
        case AST_ASSIGNMENT: {
            if (mc_assignment_op_is_compound(stmt)) {
                return mc_emit_compound_assignment(ctx, stmt);
            }
            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_PBIT_SLICE) {
                ASTNode *slice = stmt->data.assignment.left;
                ASTNode *rhs = stmt->data.assignment.right;
                const char *dst_name = slice->data.pbit_slice.object->data.ident.name;
                McSymbol *dst_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, dst_name);
                if (!dst_sym) return -1;
                
                if (slice->data.pbit_slice.is_full_block) {
                    if (mc_emit_load_acc_from_stack(ctx, dst_sym->stack_offset + 16) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push dest size
                    if (mc_emit_load_acc_from_stack(ctx, dst_sym->stack_offset) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push dest start
                } else {
                    if (mc_emit_expr(ctx, slice->data.pbit_slice.start_offset) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push start_offset
                    if (mc_emit_load_acc_from_stack(ctx, dst_sym->stack_offset) != 0) return -1; // rax = base
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (start_offset)
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1; // add rax, rcx
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push calculated start

                    if (mc_emit_expr(ctx, slice->data.pbit_slice.end_offset) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push end_offset
                    if (mc_emit_expr(ctx, slice->data.pbit_slice.start_offset) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (end_offset)
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x29) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; // sub rcx, rax
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xFF) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0) return -1; // inc rcx
                    if (mc_emit_u8(&ctx->code, 0x51) != 0) return -1; // push rcx (size)
                }
                
                if (rhs->type == AST_PBIT_SLICE) {
                    const char *src_name = rhs->data.pbit_slice.object->data.ident.name;
                    McSymbol *src_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, src_name);
                    if (!src_sym) return -1;
                    
                    if (rhs->data.pbit_slice.is_full_block) {
                        if (mc_emit_load_acc_from_stack(ctx, src_sym->stack_offset) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push src start
                    } else {
                        if (mc_emit_expr(ctx, rhs->data.pbit_slice.start_offset) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push start_offset
                        if (mc_emit_load_acc_from_stack(ctx, src_sym->stack_offset) != 0) return -1; // rax = base
                        if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (start_offset)
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; // push src start
                    }
                    
                    if (mc_emit_u8(&ctx->code, 0x5E) != 0) return -1; // pop rsi (src_start)
                    if (mc_emit_u8(&ctx->code, 0x5F) != 0) return -1; // pop rdi (dst_start)
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (size)
                    
                    if (mc_emit_u8(&ctx->code, 0xF3) != 0 || mc_emit_u8(&ctx->code, 0xA4) != 0) return -1; // rep movsb
                } else {
                    if (mc_emit_expr(ctx, rhs) != 0) return -1; // RAX = value
                    if (mc_emit_u8(&ctx->code, 0x5F) != 0) return -1; // pop rdi (dst_start)
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1; // pop rcx (size)
                    
                    if (mc_emit_u8(&ctx->code, 0xF3) != 0 || mc_emit_u8(&ctx->code, 0xAA) != 0) return -1; // rep stosb
                }
                return 0;
            }

            int right_emitted = 0;
            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_IDENT) {
                const char *left_name = stmt->data.assignment.left->data.ident.name;
                McSymbol *left_sym = left_name ? mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, left_name) : NULL;
                if (left_sym && left_sym->kind == MC_SYM_VEC_ALIAS &&
                    stmt->data.assignment.right &&
                    stmt->data.assignment.right->type == AST_CALL &&
                    stmt->data.assignment.right->data.call.func &&
                    stmt->data.assignment.right->data.call.func->type == AST_ACCESS &&
                    stmt->data.assignment.right->data.call.func->data.access.member &&
                    strncmp(stmt->data.assignment.right->data.call.func->data.access.member, "vector/read", 11) == 0 &&
                    stmt->data.assignment.right->data.call.func->data.access.object &&
                    stmt->data.assignment.right->data.call.func->data.access.object->type == AST_IDENT &&
                    stmt->data.assignment.right->data.call.arg_count == 1) {
                    const char *obj_name = stmt->data.assignment.right->data.call.func->data.access.object->data.ident.name;
                    McSymbol *obj_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, obj_name);
                    if (!obj_sym) return -1;
                    if (mc_symbol_pointer_base_to_rax(ctx, obj_sym) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
                    if (mc_emit_expr(ctx, stmt->data.assignment.right->data.call.args[0]) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x59) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x01) != 0 || mc_emit_u8(&ctx->code, 0xC8) != 0) return -1;
                    return mc_emit_vmovdqu_ymm_from_rax(ctx, left_sym->vec_reg_id);
                }
            }

            /* 检查硬件块中的硬件路径写操作（控制寄存器、标志位等） */
            if (ctx->in_hardware_block && stmt->data.assignment.left &&
                stmt->data.assignment.left->type == AST_ACCESS) {
                
                const char *member_path = stmt->data.assignment.left->data.access.member;
                ASTNode *right = stmt->data.assignment.right;
                char full_path[256];
                int has_full_path = (mc_build_access_path(stmt->data.assignment.left, full_path, sizeof(full_path)) == 0);
                
                uint8_t temp_opcodes[16];
                int opcode_len = 0;
                
                /* 先生成右侧表达式，结果会在RAX中 */
                if (right && mc_emit_expr(ctx, right) != 0) {
                    return -1;
                }
                right_emitted = 1;
                
                /* 识别控制寄存器写操作：/Current\Control\CRx = value => MOV CRx, RAX */
                if ((strstr(member_path, "Control") != NULL &&
                     (strstr(member_path, "CR") != NULL || strstr(member_path, "PTCR") != NULL)) ||
                    (has_full_path && (strstr(full_path, "CPU/Current/Control/CR") != NULL ||
                                       strstr(full_path, "CPU/Current/Control/PTCR") != NULL)) ||
                    strstr(member_path, "/Current") != NULL) {
                    
                    if (strstr(member_path, "PTCR") != NULL ||
                        (has_full_path && strstr(full_path, "PTCR") != NULL)) {
                        opcode_len = hw_generate_control_reg_write("PTCR", temp_opcodes);
                        if (opcode_len > 0 && opcode_len <= 16) {
                            for (int i = 0; i < opcode_len; i++) {
                                if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                    return -1;
                                }
                            }
                            return 0;
                        }
                    }

                    /* 提取寄存器名 - 查找任何CR后跟数字的模式 */
                    const char *cr_pos = strstr(member_path, "CR");
                    if (cr_pos && (cr_pos[2] == '0' || cr_pos[2] == '2' || cr_pos[2] == '3' ||
                                   cr_pos[2] == '4' || cr_pos[2] == '8')) {
                        char cr_name[10];
                        snprintf(cr_name, sizeof(cr_name), "CR%c", cr_pos[2]);  /* CR0, CR2 etc */
                        
                        /* 生成 MOV CRx, RAX 指令 */
                        opcode_len = hw_generate_control_reg_write(cr_name, temp_opcodes);
                        
                        if (opcode_len > 0 && opcode_len <= 16) {
                            for (int i = 0; i < opcode_len; i++) {
                                if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                    return -1;
                                }
                            }
                            return 0;
                        }
                    }
                }
                /* 识别RFLAGS写操作：\Value = value => PUSH RAX; POPFQ */
                else if (strstr(member_path, "\\Value") != NULL ||
                         (has_full_path && strstr(full_path, "CPU/Flags/Value") != NULL)) {
                    
                    /* 生成 PUSH RAX; POPFQ */
                    opcode_len = hw_generate_flag_write(temp_opcodes);
                    
                    if (opcode_len > 0 && opcode_len <= 16) {
                        for (int i = 0; i < opcode_len; i++) {
                            if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                return -1;
                            }
                        }
                        return 0;
                    }
                }
                /* 识别中断标志写操作：\Interrupt/Enable = true/false => STI/CLI */
                else if ((strstr(member_path, "Flags") != NULL &&
                          strstr(member_path, "Interrupt") != NULL) ||
                         (has_full_path && strstr(full_path, "CPU/Flags/Interrupt/Enable") != NULL)) {
                    
                    /* 检查右侧是否是true/false字面量 */
                    if (right && right->type == AST_LITERAL && !right->data.literal.is_float) {
                        int64_t value = right->data.literal.value.int_value;
                        
                        if (value != 0) {
                            /* STI - 启用中断 */
                            opcode_len = hw_generate_sti(temp_opcodes);
                        } else {
                            /* CLI - 禁用中断 */
                            opcode_len = hw_generate_cli(temp_opcodes);
                        }
                        
                        if (opcode_len > 0 && opcode_len <= 16) {
                            for (int i = 0; i < opcode_len; i++) {
                                if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                                    return -1;
                                }
                            }
                            return 0;
                        }
                    }
                }
                /* 识别MSR写操作：/MSR\ = value => 设置ECX为MSR索引，RAX有值，然后WRMSR */
                else if ((has_full_path && strstr(full_path, "CPU/MSR/") != NULL) ||
                         strstr(member_path, "/MSR\\") != NULL) {
                    if (has_full_path && strstr(full_path, "CPU/MSR/LSTAR") != NULL) {
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov rdx, rax */
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0 || mc_emit_u8(&ctx->code, 0xEA) != 0 || mc_emit_u8(&ctx->code, 32) != 0) return -1; /* shr rdx, 32 */
                        if (mc_emit_u8(&ctx->code, 0xB9) != 0 || mc_emit_u32(&ctx->code, 0xC0000082u) != 0) return -1; /* mov ecx, LSTAR */
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x30) != 0) return -1; /* wrmsr */
                        return 0;
                    }
                    if (has_full_path && strstr(full_path, "CPU/MSR/STAR") != NULL) {
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0xC1) != 0 || mc_emit_u8(&ctx->code, 0xEA) != 0 || mc_emit_u8(&ctx->code, 32) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0xB9) != 0 || mc_emit_u32(&ctx->code, 0xC0000081u) != 0) return -1; /* mov ecx, STAR */
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x30) != 0) return -1;
                        return 0;
                    }
                    if (has_full_path && strstr(full_path, "CPU/MSR/EFER/Syscall/Enable") != NULL) {
                        int enable = 1;
                        if (right && right->type == AST_LITERAL && !right->data.literal.is_float) {
                            enable = (right->data.literal.value.int_value != 0);
                        }
                        if (mc_emit_u8(&ctx->code, 0xB9) != 0 || mc_emit_u32(&ctx->code, 0xC0000080u) != 0) return -1; /* EFER */
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x32) != 0) return -1; /* rdmsr */
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0xBA) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, enable ? 0xE8 : 0xF0) != 0) return -1; /* bts/btr eax, imm8 */
                        if (mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x0F) != 0 || mc_emit_u8(&ctx->code, 0x30) != 0) return -1; /* wrmsr */
                        return 0;
                    }
                    opcode_len = hw_generate_wrmsr(temp_opcodes);
                    if (opcode_len > 0 && opcode_len <= 16) {
                        for (int i = 0; i < opcode_len; i++) {
                            if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) return -1;
                        }
                        return 0;
                    }
                }
            }

            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_ACCESS) {
                char access_global_path[256];
                if (mc_build_access_path(stmt->data.assignment.left, access_global_path, sizeof(access_global_path)) == 0) {
                    McSymbol *gsym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, access_global_path);
                    /* CR-10: a zero-tail (BSS) global is addressed like any other global
                     * (`mc_emit_global_addr` handles both kinds).  Testing MC_SYM_GLOBAL
                     * alone made `g/<no-init-global> = v` emit no store at all, rc=0. */
                    if (gsym && (gsym->kind == MC_SYM_GLOBAL || gsym->kind == MC_SYM_PULSE_MEM)) {
                        uint32_t width = mc_type_size_from_name(ctx, gsym->type_name);
                        McStoreGuard sg;
                        if (width == 0 || width > 8) width = 8;
                        if (mc_store_guard_begin(ctx, &sg) != 0) return -1;
                        if (!right_emitted && stmt->data.assignment.right && mc_emit_expr(ctx, stmt->data.assignment.right) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
                        if (mc_emit_global_addr(ctx, gsym, 0) != 0) return -1;
                        if (mc_store_guard_commit(ctx, &sg, 0, width) != 0) return -1;
                        return mc_store_guard_end(ctx, &sg);
                    }
                }
                if (stmt->data.assignment.left->data.access.member &&
                    strcmp(stmt->data.assignment.left->data.access.member, "[index]") == 0 &&
                    stmt->data.assignment.left->data.access.index_expr) {
                    uint32_t elem_size = mc_access_index_elem_size(ctx, stmt->data.assignment.left);
                    McStoreGuard sg;
                    if (mc_store_guard_begin(ctx, &sg) != 0) return -1;
                    if (stmt->data.assignment.right && mc_emit_expr(ctx, stmt->data.assignment.right) != 0) return -1;
                    if (mc_emit_coerce_acc_to_type(ctx,
                                                   mc_expr_scalar_class(ctx, stmt->data.assignment.right),
                                                   mc_access_runtime_type_name(ctx, stmt->data.assignment.left)) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* value */
                    if (mc_emit_indexed_address(ctx, stmt->data.assignment.left) != 0) {
                        /* CR-10: the element address could not be built.  This used to
                         * "drop the saved value, restore the guards, keep the pipeline
                         * alive and report success" -- i.e. the store vanished with rc=0. */
                        char path[256];
                        path[0] = '\0';
                        (void)mc_build_access_path(stmt->data.assignment.left, path, sizeof(path));
                        if (mc_emit_u8(&ctx->code, 0x58) != 0) return -1;
                        if (mc_store_guard_end(ctx, &sg) != 0) return -1;
                        mc_lvalue_error(ctx, stmt, path[0] ? path : "<indexed target>", NULL,
                                        "the element address could not be computed", NULL);
                        return -1;
                    }
                    if (mc_store_guard_commit(ctx, &sg, 0, elem_size) != 0) return -1;
                    return mc_store_guard_end(ctx, &sg);
                }

                {
                    const char *field_type = NULL;
                    uint32_t field_size = 0;
                    McStoreGuard sg;
                    if (mc_store_guard_begin(ctx, &sg) != 0) return -1;
                    if (!right_emitted && stmt->data.assignment.right && mc_emit_expr(ctx, stmt->data.assignment.right) != 0) return -1;
                    if (mc_emit_coerce_acc_to_type(ctx,
                                                   mc_expr_scalar_class(ctx, stmt->data.assignment.right),
                                                   mc_access_runtime_type_name(ctx, stmt->data.assignment.left)) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* save value in RAX */
                    if (mc_emit_address_of_access(ctx, stmt->data.assignment.left, &field_type, &field_size) == 0) {
                        if (mc_store_guard_commit(ctx, &sg, 0, field_size) != 0) return -1;
                        return mc_store_guard_end(ctx, &sg);
                    }
                    /* CR-10: the field address could not be built.  The old code
                     * discarded the saved value and fell out of the `if` -- no store,
                     * no diagnostic, rc=0. */
                    {
                        char path[256];
                        path[0] = '\0';
                        (void)mc_build_access_path(stmt->data.assignment.left, path, sizeof(path));
                        if (mc_emit_u8(&ctx->code, 0x58) != 0) return -1;
                        if (mc_store_guard_end(ctx, &sg) != 0) return -1;
                        mc_lvalue_error(ctx, stmt, path[0] ? path : "<field target>", NULL,
                                        "the member address could not be computed", NULL);
                        return -1;
                    }
                }
            }
            
            if (stmt->data.assignment.left && stmt->data.assignment.left->type == AST_IDENT) {
                const char *left_name = stmt->data.assignment.left->data.ident.name;
                McSymbol *sym;
                char reg_name[64];
                int reg_id;
                int acc_guard = -1;   /* R-41: 见 mc_emit_preserve_acc_begin */
                McStructInfo *st = NULL;
                
                if (mc_is_struct_init_call(ctx, stmt->data.assignment.right, &st)) {
                    sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, left_name);
                    if (sym && sym->kind == MC_SYM_STACK) {
                        ASTNode *call = stmt->data.assignment.right;
                        int j;
                        for (j = 0; j + 1 < call->data.call.arg_count; j += 2) {
                            ASTNode *fname_node = call->data.call.args[j];
                            ASTNode *fval_node = call->data.call.args[j+1];
                            if (fname_node->type == AST_IDENT) {
                                McStructField *field = mc_find_struct_field(st, fname_node->data.ident.name);
                                if (field) {
                                    uint32_t width = field->size > 0 ? field->size : 8;
                                    if (width > 8) width = 8;
                                    if (mc_emit_expr(ctx, fval_node) != 0) return -1;
                                    if (mc_emit_store_acc_to_base_disp_width(ctx, 5, sym->stack_offset + field->offset, width) != 0) return -1;
                                }
                            }
                        }
                        return 0;
                    }
                }

                /* R-41: 左值必须先解析，才能决定要不要保住 RAX。
                 * 表达式求值以 RAX 为累加器，`mov X, RAX` 之后 RAX 里留的是表达式值，
                 * 于是 `reg<"rcx"> = 0` 会静默清掉作者刚装好的 RAX。
                 * 详见 mc_emit_preserve_acc_begin 上方的取证说明。 */
                acc_guard = -1;
                if (left_name) {
                    McSymbol *pre_sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, left_name);
                    if (pre_sym && pre_sym->kind == MC_SYM_REG_ALIAS) {
                        acc_guard = pre_sym->reg_id;
                    } else if (!pre_sym) {
                        int pre_id = mc_reg_id_from_name(left_name);
                        if (pre_id < 0 && mc_parse_reg_pseudo(left_name, reg_name, sizeof(reg_name)) == 0) {
                            pre_id = mc_reg_id_from_name(reg_name);
                        }
                        if (pre_id >= 0) acc_guard = pre_id;
                    }
                }
                if (mc_emit_preserve_acc_begin(ctx, acc_guard) != 0) return -1;

                if (mc_emit_expr(ctx, stmt->data.assignment.right) != 0) return -1;

                if (left_name) {
                    if (mc_parse_reg_pseudo_any(left_name, reg_name, sizeof(reg_name)) == 0) {
                        if (strcmp(reg_name, "ss") == 0) {
                            if (mc_emit_u8(&ctx->code, 0x8E) != 0 || mc_emit_u8(&ctx->code, 0xD0) != 0) return -1; /* mov ss, ax */
                            return mc_emit_preserve_acc_end(ctx, acc_guard);
                        }
                        if (strcmp(reg_name, "cs") == 0) {
                            if (stmt->data.assignment.right &&
                                stmt->data.assignment.right->type == AST_LITERAL &&
                                !stmt->data.assignment.right->data.literal.is_float) {
                                ctx->pending_cs_selector = (uint16_t)(stmt->data.assignment.right->data.literal.value.int_value & 0xFFFFu);
                                ctx->pending_cs_valid = 1;
                            } else {
                                ctx->pending_cs_valid = 0;
                            }
                            return mc_emit_preserve_acc_end(ctx, acc_guard);
                        }
                    }

                        sym = mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, left_name);
                        if (sym) {
                            if (sym->kind == MC_SYM_STACK) {
                                if (mc_emit_coerce_acc_to_type(ctx,
                                                               mc_expr_scalar_class(ctx, stmt->data.assignment.right),
                                                               sym->type_name) != 0) return -1;
                                if (mc_emit_store_acc_to_stack(ctx, sym->stack_offset) != 0) return -1;
                                return mc_emit_preserve_acc_end(ctx, acc_guard);
                            }
                            if (sym->kind == MC_SYM_REG_ALIAS) {
                                if (mc_emit_coerce_acc_to_type(ctx,
                                                               mc_expr_scalar_class(ctx, stmt->data.assignment.right),
                                                               sym->type_name) != 0) return -1;
                                if (mc_emit_mov_reg_id_from_acc(ctx, sym->reg_id) != 0) return -1;
                                return mc_emit_preserve_acc_end(ctx, acc_guard);
                            }
                            if (sym->kind == MC_SYM_VEC_ALIAS) return mc_emit_preserve_acc_end(ctx, acc_guard);
                        }

                        sym = mc_find_symbol(ctx->global_symbols, ctx->global_symbol_count, left_name);
                        /* CR-10: see the note above -- PulseMemory (BSS) globals are
                         * addressed identically, and excluding them silently dropped the
                         * store (`g/ps/a = 0x1111` emitted no store and no address). */
                        if (sym && (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM)) {
                            uint32_t width = mc_type_size_from_name(ctx, sym->type_name);
                            McStoreGuard sg;
                            if (width == 0 || width > 8) width = 8;
                            /* The right-hand side was already evaluated above (its value is
                             * in RAX), so only the scratch protection can still apply here.
                             * Keep the RAX guard anyway: it costs nothing when RAX is not
                             * bound and it leaves RAX holding the expression value instead
                             * of the destination address. */
                            if (mc_store_guard_begin(ctx, &sg) != 0) return -1;
                            if (mc_emit_coerce_acc_to_type(ctx,
                                                           mc_expr_scalar_class(ctx, stmt->data.assignment.right),
                                                           sym->type_name) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1; /* save RHS */
                            if (mc_emit_global_addr(ctx, sym, 0) != 0) return -1;
                            if (mc_store_guard_commit(ctx, &sg, 0, width) != 0) return -1;
                            if (mc_store_guard_end(ctx, &sg) != 0) return -1;
                            return mc_emit_preserve_acc_end(ctx, acc_guard);
                        }

                        reg_id = mc_reg_id_from_name(left_name);
                    if (reg_id >= 0) {
                        if (mc_emit_mov_reg_id_from_acc(ctx, reg_id) != 0) return -1;
                        return mc_emit_preserve_acc_end(ctx, acc_guard);
                    }

                    if (mc_parse_reg_pseudo(left_name, reg_name, sizeof(reg_name)) == 0) {
                        reg_id = mc_reg_id_from_name(reg_name);
                        if (reg_id >= 0) {
                            if (mc_emit_mov_reg_id_from_acc(ctx, reg_id) != 0) return -1;
                            /* R-47: a bare `reg<"X"> = ...` binds X just as a declaration does,
                             * so later store sequences must keep their scratch off X. */
                            mc_note_reg_binding(ctx, reg_id);
                            return mc_emit_preserve_acc_end(ctx, acc_guard);
                        }
                    }
                }

                /* CR-10: nothing above matched -- `left_name` is not a local, a global,
                 * a physical register, a segment selector or a pseudo-register, so there
                 * is no storage to write to.  This fell straight through to "success":
                 * `g/nosuch/global = 5` emitted NO store at all, created no symbol, and
                 * returned rc=0 with no printed diagnostic. */
                {
                    char hint[320];
                    mc_lvalue_separator_hint(ctx, left_name, NULL, hint, sizeof(hint));
                    mc_lvalue_error(ctx, stmt, left_name, NULL,
                                    "the target is not a declared local, global, field, register "
                                    "or segment selector", hint);
                }
                return -1;
            }

            /* 普通赋值处理 */
            return mc_emit_expr(ctx, stmt->data.assignment.right);
        }
        case AST_BLOCK:
            for (i = 0; i < stmt->data.block.stmt_count; i++) {
                if (mc_emit_stmt(ctx, stmt->data.block.statements[i]) != 0) return -1;
            }
            return 0;
        case AST_IF_STMT:
            l_else = mc_new_label(ctx);
            l_end = mc_new_label(ctx);
            if (l_else < 0 || l_end < 0) return -1;
            if (mc_emit_condition(ctx, stmt->data.if_stmt.condition) != 0) return -1;
            if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1;
            if (mc_emit_jz_label(ctx, l_else) != 0) return -1;
            if (mc_emit_stmt(ctx, stmt->data.if_stmt.then_branch) != 0) return -1;
            if (mc_emit_jmp_label(ctx, l_end) != 0) return -1;
            if (mc_bind_label(ctx, l_else) != 0) return -1;
            if (stmt->data.if_stmt.else_branch && mc_emit_stmt(ctx, stmt->data.if_stmt.else_branch) != 0) return -1;
            return mc_bind_label(ctx, l_end);
        /* === 1. 重构 WHILE 循环的代码生成（加入嵌套安全 break_label 跟踪） === */
        case AST_WHILE_STMT: {
            int saved_break = ctx->break_label; /* 保存上一层循环的退出目标（支持嵌套） */
            int saved_continue = ctx->continue_label; /* SD-8: 保存外层的 continue 目标 */
            l_loop = mc_new_label(ctx);
            l_break = mc_new_label(ctx);
            if (l_loop < 0 || l_break < 0) return -1;
            
            ctx->break_label = l_break; /* 绑定本层循环的目标跳出点 */
            /* SD-8：`continue` 必须回到循环头（即重新求值条件），所以目标是 l_loop 本身。
             * 修复前 `continue` 根本没有被发射，而是落到 `default: return 0` —— 静默空操作。 */
            ctx->continue_label = l_loop;

            if (mc_bind_label(ctx, l_loop) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            if (mc_emit_condition(ctx, stmt->data.while_stmt.condition) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            if (mc_emit_jz_label(ctx, l_break) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            
            /* 编译循环体：此时内部若有 break/continue，将直接访问本层的 label */
            if (mc_emit_stmt(ctx, stmt->data.while_stmt.body) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            if (mc_emit_jmp_label(ctx, l_loop) != 0) { ctx->break_label = saved_break; ctx->continue_label = saved_continue; return -1; }
            
            int ret = mc_bind_label(ctx, l_break);
            ctx->break_label = saved_break; /* 恢复原有的外层循环退出点 */
            ctx->continue_label = saved_continue;
            return ret;
        }

        /* === 2. BREAK / CONTINUE === */
        case AST_BREAK_STMT:
            if (ctx->break_label >= 0) {
                /* 发射直接跳转指令至当前最内层循环的 l_break */
                return mc_emit_jmp_label(ctx, ctx->break_label);
            }
            /* SD-8（不许静默）：循环外的 break 曾经静默 `return 0`，整条语句消失。 */
            mc_error(ctx, stmt, "'break' outside a loop (SD-8: an unimplementable control "
                                "transfer is a compile error, never a silent no-op)");
            return -1;
        case AST_CONTINUE_STMT:
            if (ctx->continue_label >= 0) {
                /* SD-8：回到最内层循环头（while 的 l_loop 就是条件求值处）。 */
                return mc_emit_jmp_label(ctx, ctx->continue_label);
            }
            mc_error(ctx, stmt, "'continue' outside a loop (SD-8)");
            return -1;
        case AST_METAL_BLOCK:
            for (i = 0; i < stmt->data.metal_block.stmt_count; i++) {
                if (mc_emit_stmt(ctx, stmt->data.metal_block.statements[i]) != 0) return -1;
            }
            return 0;
        case AST_WIN_BLOCK: {
            int saved_in_win_block = ctx->in_win_block;
            ctx->in_win_block = 1;
            for (i = 0; i < stmt->data.win_block.stmt_count; i++) {
                if (mc_emit_stmt(ctx, stmt->data.win_block.statements[i]) != 0) {
                    ctx->in_win_block = saved_in_win_block;
                    return -1;
                }
            }
            ctx->in_win_block = saved_in_win_block;
            return 0;
        }
        
        case AST_SILICON_BLOCK:
            /* 硅基语义块 - 直接生成x86-64机器码 */
            if (stmt->data.silicon_block.statements) {
                for (i = 0; i < stmt->data.silicon_block.stmt_count; i++) {
                    ASTNode *sil_stmt = stmt->data.silicon_block.statements[i];
                    if (!sil_stmt) continue;
                    
                    switch (sil_stmt->type) {
                        case AST_MICROARCH_CONFIG: {
                            /* MSR/EFER配置 -> rdmsr / bts / wrmsr */
                            for (int j = 0; j < sil_stmt->data.microarch_config.config_count; j++) {
                                const char *reg = sil_stmt->data.microarch_config.register_names[j];
                                const char *prop = sil_stmt->data.microarch_config.property_names[j];
                                
                                if (strcmp(reg, "MSR/EFER") == 0) {
                                    /* mov $0xc0000080, %ecx: b9 80 00 00 c0 */
                                    if (mc_emit_u8(&ctx->code, 0xb9) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0x80) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0xc0) != 0) return -1;
                                    
                                    /* rdmsr: 0f 32 */
                                    if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0x32) != 0) return -1;
                                    
                                    /* bts $bit, %rax: 48 0f ba e8 bit */
                                    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0xba) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0xe8) != 0) return -1;
                                    
                                    if (strcmp(prop, "Syscall/Enable") == 0) {
                                        if (mc_emit_u8(&ctx->code, 0) != 0) return -1;  /* 位0 */
                                    } else if (strcmp(prop, "Long/Mode") == 0) {
                                        if (mc_emit_u8(&ctx->code, 8) != 0) return -1;  /* 位8 */
                                    } else if (strcmp(prop, "Nx/Enable") == 0) {
                                        if (mc_emit_u8(&ctx->code, 11) != 0) return -1; /* 位11 */
                                    } else {
                                        if (mc_emit_u8(&ctx->code, 0) != 0) return -1;
                                    }
                                    
                                    /* wrmsr: 0f 30 */
                                    if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                                    if (mc_emit_u8(&ctx->code, 0x30) != 0) return -1;
                                }
                            }
                            break;
                        }
                        
                        case AST_PIPELINE_BLOCK: {
                            uint32_t behavior = sil_stmt->data.pipeline_block.behavior_flags;
                            if (behavior & PIPELINE_SERIALIZE) {
                                /* mfence: 0f ae f0 */
                                if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xae) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xf0) != 0) return -1;
                            }
                            break;
                        }
                        
                        case AST_PIPELINE_BARRIER: {
                            uint32_t bmode = sil_stmt->data.pipeline_barrier.barrier_mode;
                            if (bmode == PIPELINE_BARRIER_LOAD) {
                                /* lfence: 0f ae e8 */
                                if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xae) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xe8) != 0) return -1;
                            } else if (bmode == PIPELINE_BARRIER_STORE) {
                                /* sfence: 0f ae f8 */
                                if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xae) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xf8) != 0) return -1;
                            } else if (bmode == PIPELINE_BARRIER_FULL) {
                                /* mfence: 0f ae f0 */
                                if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xae) != 0) return -1;
                                if (mc_emit_u8(&ctx->code, 0xf0) != 0) return -1;
                            }
                            break;
                        }
                        
                        case AST_CACHE_OPERATION: {
                            /* clflush [rax]: 0f ae 38 */
                            if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0xae) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0x38) != 0) return -1;
                            break;
                        }
                        
                        case AST_PREFETCH_OPERATION: {
                            const char *hint = sil_stmt->data.prefetch_operation.hint_type;
                            /* prefetch指令格式: 0f 18 /0-3 [rax] */
                            if (mc_emit_u8(&ctx->code, 0x0f) != 0) return -1;
                            if (mc_emit_u8(&ctx->code, 0x18) != 0) return -1;
                            
                            if (hint && strcmp(hint, "T1") == 0) {
                                if (mc_emit_u8(&ctx->code, 0x10) != 0) return -1;
                            } else if (hint && strcmp(hint, "T2") == 0) {
                                if (mc_emit_u8(&ctx->code, 0x18) != 0) return -1;
                            } else if (hint && strcmp(hint, "NTA") == 0) {
                                if (mc_emit_u8(&ctx->code, 0x00) != 0) return -1;
                            } else {
                                if (mc_emit_u8(&ctx->code, 0x08) != 0) return -1; /* T0 */
                            }
                            break;
                        }
                        
                        default:
                            break;
                    }
                }
            }
            return 0;
        
        /* ==================== 硬件层节点代码生成（直接机器码） ==================== */
        
        case AST_HW_ISA_CALL: {
            /** hardware\isa\*() ISA 直通调用 - 工业级实现
             *
             * 前端已经预计算了完整的操作码字节，包括：
             * - REX 前缀（如果需要）
             * - 操作码字节
             * - ModRM/SIB 字节
             * - 立即数
             * - 位移
             *
             * 代码生成器的责任仅仅是将这些字节按原样输出。
             * 不做任何假设，不做任何简化。
             */
            
            if (!ctx->in_hardware_block) {
                mc_error(ctx, stmt,
                         "'hardware\\isa\\...' is only valid inside a hardware { } block");
                return -1;
            }
            if (stmt->data.hw_isa_call.isa_operation &&
                mc_emit_hw_isa_param_call(ctx,
                                          stmt->data.hw_isa_call.isa_operation,
                                          stmt->data.hw_isa_call.operands,
                                          stmt->data.hw_isa_call.operand_count) == 0) {
                return 0;
            }

            if (stmt->data.hw_isa_call.isa_operation &&
                strcmp(stmt->data.hw_isa_call.isa_operation, "goto") == 0) {
                if (stmt->data.hw_isa_call.operand_count < 1 ||
                    !stmt->data.hw_isa_call.operands ||
                    !stmt->data.hw_isa_call.operands[0]) {
                    return -1;
                }
                if (mc_emit_expr(ctx, stmt->data.hw_isa_call.operands[0]) != 0) return -1;
                if (ctx->pending_cs_valid) {
                    if (mc_emit_u8(&ctx->code, 0xB9) != 0) return -1;
                    if (mc_emit_u32(&ctx->code, (uint32_t)ctx->pending_cs_selector) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x51) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x50) != 0) return -1;
                    if (ctx->machine_bits == 64) {
                        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W prefix for 64-bit RETFQ */
                    }
                    if (mc_emit_u8(&ctx->code, 0xCB) != 0) return -1;
                    ctx->pending_cs_valid = 0;
                } else {
                    if (mc_emit_u8(&ctx->code, 0xFF) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xE0) != 0) return -1;
                }
                return 0;
            }

            /* lgdt/lidt 需要内存操作数。约定：先将操作数地址计算到 RAX，再发射 [RAX] 形式。 */
            if (stmt->data.hw_isa_call.isa_operation &&
                (strcmp(stmt->data.hw_isa_call.isa_operation, "lgdt") == 0 ||
                 strcmp(stmt->data.hw_isa_call.isa_operation, "lidt") == 0)) {
                if (stmt->data.hw_isa_call.operand_count < 1 ||
                    !stmt->data.hw_isa_call.operands ||
                    !stmt->data.hw_isa_call.operands[0]) {
                    return -1;
                }
                if (mc_emit_expr(ctx, stmt->data.hw_isa_call.operands[0]) != 0) {
                    return -1;
                }
                if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x01) != 0) return -1;
                if (mc_emit_u8(&ctx->code,
                               strcmp(stmt->data.hw_isa_call.isa_operation, "lgdt") == 0 ? 0x10 : 0x18) != 0) {
                    return -1;
                }
                return 0;
            }

            /* 如果操作码还没有生成（opcode_length==0），现在生成它 */
            if (stmt->data.hw_isa_call.opcode_length == 0 && stmt->data.hw_isa_call.isa_operation) {
                uint8_t temp_opcodes[16];
                int isa_opcode_len = hw_generate_isa_opcode(stmt->data.hw_isa_call.isa_operation, temp_opcodes);
                
                if (isa_opcode_len > 0 && isa_opcode_len <= 16) {
                    stmt->data.hw_isa_call.opcode_length = isa_opcode_len;
                    for (int i = 0; i < isa_opcode_len; i++) {
                        stmt->data.hw_isa_call.opcode_bytes[i] = temp_opcodes[i];
                    }
                } else if (isa_opcode_len < 0) {
                    /* 未识别的ISA操作 */
                    return -1;
                }
            }
            
            if (stmt->data.hw_isa_call.opcode_length > 0 &&
                stmt->data.hw_isa_call.opcode_length <= 16) {
                
                /* 直接输出前端预计算的所有操作码字节 */
                for (int i = 0; i < stmt->data.hw_isa_call.opcode_length; i++) {
                    uint8_t byte = stmt->data.hw_isa_call.opcode_bytes[i];
                    if (mc_emit_u8(&ctx->code, byte) != 0) {
                        return -1;
                    }
                }
            } else {
                /* 如果没有预计算的操作码（这不应该发生），返回错误 */
                /* 不生成任何后备代码 - 这表示前端有问题 */
                return -1;
            }
            return 0;
        }
        
        case AST_HW_BLOCK: {
            /* hardware { ... } 硬件层块 - 设置上下文后递归处理 */
            int saved_hw_flag = ctx->in_hardware_block;
            ctx->in_hardware_block = 1;
            
            if (stmt->data.hw_block.stmt_count > 0) {
                for (int j = 0; j < stmt->data.hw_block.stmt_count; j++) {
                    if (mc_emit_stmt(ctx, stmt->data.hw_block.statements[j]) != 0) {
                        ctx->in_hardware_block = saved_hw_flag;
                        return -1;
                    }
                }
            }
            
            ctx->in_hardware_block = saved_hw_flag;
            return 0;
        }
        
        case AST_HW_PORT_IO: {
            /** 端口I/O操作 - 工业级 IN/OUT 指令生成
             * 支持 8/16/32/64 位端口操作
             * 根据端口号范围智能选择 imm8 立即数寻址或 DX 寄存器间接寻址
             */
            ASTNode *port_type = stmt->data.hw_port_io.port_type;
            uint16_t port_num = stmt->data.hw_port_io.port_number;
            int is_read = stmt->data.hw_port_io.is_read;

            /* 根据 port_type 确定操作数大小 */
            int port_size = 8;  /* 默认 UInt8 */
            if (port_type && port_type->type == AST_TYPE) {
                const char *type_name = port_type->data.type.name;
                if (strcmp(type_name, "UInt16") == 0) {
                    port_size = 16;
                } else if (strcmp(type_name, "UInt32") == 0) {
                    port_size = 32;
                } else if (strcmp(type_name, "UInt64") == 0) {
                    port_size = 64;
                }
            }

            /* 修复 1：若是写操作，必须先调用 mc_emit_expr 评估右值，并加载到累加器（RAX/AL）中 */
            if (!is_read) {
                if (stmt->data.hw_port_io.operand) {
                    if (mc_emit_expr(ctx, stmt->data.hw_port_io.operand) != 0) return -1;
                } else {
                    return -1; /* 写端口缺少要写入的操作数 */
                }
            }

            /* 寻址智能选择：若端口号大于 0xFF，必须先使用 DX 寄存器中转（MOV DX, imm16） */
            if (port_num > 0xFF) {
                if (mc_emit_u8(&ctx->code, 0xBA) != 0) return -1; /* MOV DX, imm16 */
                if (mc_emit_u16(&ctx->code, port_num) != 0) return -1;
            }

            if (is_read) {
                /* IN 指令 - 从端口读取到累加器 */
                if (port_num <= 0xFF) {
                    /* 立即数寻址：IN AL/AX/EAX, imm8 */
                    switch (port_size) {
                        case 8:
                            if (mc_emit_u8(&ctx->code, 0xE4) != 0) return -1; /* IN AL, imm8 */
                            if (mc_emit_u8(&ctx->code, (uint8_t)port_num) != 0) return -1;
                            break;
                        case 16:
                            if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* Operand-size override */
                            if (mc_emit_u8(&ctx->code, 0xE5) != 0) return -1; /* IN AX, imm8 */
                            if (mc_emit_u8(&ctx->code, (uint8_t)port_num) != 0) return -1;
                            break;
                        case 32:
                            if (mc_emit_u8(&ctx->code, 0xE5) != 0) return -1; /* IN EAX, imm8 */
                            if (mc_emit_u8(&ctx->code, (uint8_t)port_num) != 0) return -1;
                            break;
                        case 64:
                            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W */
                            if (mc_emit_u8(&ctx->code, 0xE5) != 0) return -1; /* IN RAX, imm8 */
                            if (mc_emit_u8(&ctx->code, (uint8_t)port_num) != 0) return -1;
                            break;
                        default:
                            return -1;
                    }
                } else {
                    /* DX 寄存器寻址：IN AL/AX/EAX, DX */
                    switch (port_size) {
                        case 8:
                            if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1; /* IN AL, DX */
                            break;
                        case 16:
                            if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1; /* Operand-size override */
                            if (mc_emit_u8(&ctx->code, 0xED) != 0) return -1; /* IN AX, DX */
                            break;
                        case 32:
                            if (mc_emit_u8(&ctx->code, 0xED) != 0) return -1; /* IN EAX, DX */
                            break;
                        case 64:
                            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* REX.W */
                            if (mc_emit_u8(&ctx->code, 0xED) != 0) return -1; /* IN RAX, DX */
                            break;
                        default:
                            return -1;
                    }
                }
            } else {
                /* OUT 指令 - 从累加器写入到端口 */
                switch (port_size) {
                    case 8: {
                        /* OUT imm8, AL: EE imm8 */
                        if (mc_emit_u8(&ctx->code, 0xEE) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, (uint8_t)port_num) != 0) return -1;
                        break;
                    }
                    case 16: {
                        /* OUT imm8, AX: 66 EF imm8 */
                        if (mc_emit_u8(&ctx->code, 0x66) != 0) return -1;  /* operand-size override */
                        if (mc_emit_u8(&ctx->code, 0xEF) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, (uint8_t)port_num) != 0) return -1;
                        break;
                    }
                    case 32: {
                        /* OUT imm8, EAX: EF imm8 */
                        if (mc_emit_u8(&ctx->code, 0xEF) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, (uint8_t)port_num) != 0) return -1;
                        break;
                    }
                    case 64: {
                        /* OUT imm8, RAX: 48 EF imm8 */
                        if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;  /* REX.W */
                        if (mc_emit_u8(&ctx->code, 0xEF) != 0) return -1;
                        if (mc_emit_u8(&ctx->code, (uint8_t)port_num) != 0) return -1;
                        break;
                    }
                    default:
                        return -1;  /* 不支持的端口宽度 */
                }
            }
            
            return 0;
        }
        
        case AST_HW_CONTROL_REG: {
            /* CPU 控制寄存器访问：CPU/Current\Control\CR0 */
            uint8_t temp_opcodes[16];
            int opcode_len = 0;
            const char *reg_name = stmt->data.hw_control_reg.reg_name;
            
            if (!ctx->in_hardware_block) {
                return -1;
            }
            
            if (stmt->data.hw_control_reg.value) {
                /* 写操作：先生成值到RAX，然后MOV CRx, RAX */
                
                /* 生成值表达式代码到RAX */
                if (mc_emit_expr(ctx, stmt->data.hw_control_reg.value) != 0) {
                    return -1;
                }
                
                /* 生成 MOV CRx, RAX 指令 */
                opcode_len = hw_generate_control_reg_write(reg_name, temp_opcodes);
                if (opcode_len <= 0 || opcode_len > 16) {
                    return -1;
                }
                
                /* 输出机器码字节 */
                for (int i = 0; i < opcode_len; i++) {
                    if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                        return -1;
                    }
                }
            } else {
                /* 读操作：生成 MOV RAX, CRx */
                opcode_len = hw_generate_control_reg_read(reg_name, temp_opcodes);
                if (opcode_len <= 0 || opcode_len > 16) {
                    return -1;
                }
                
                for (int i = 0; i < opcode_len; i++) {
                    if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                        return -1;
                    }
                }
            }
            
            return 0;
        }
        
        case AST_HW_FLAG_ACCESS: {
            /* CPU RFLAGS 标志位访问：CPU/Flags\Interrupt/Enable */
            uint8_t temp_opcodes[16];
            int opcode_len = 0;
            const char *flag_name = stmt->data.hw_flag_access.flag_name;
            
            if (!ctx->in_hardware_block) {
                return -1;
            }
            
            /* 特殊处理 IF (Interrupt Flag) 和其他常见标志 */
            if (strcmp(flag_name, "Interrupt/Enable") == 0 || strcmp(flag_name, "IF") == 0) {
                if (stmt->data.hw_flag_access.value) {
                    /* 设置IF标志位 - STI指令 */
                    opcode_len = hw_generate_sti(temp_opcodes);
                } else {
                    /* 清除IF标志位 - CLI指令 */
                    opcode_len = hw_generate_cli(temp_opcodes);
                }
                
                if (opcode_len <= 0) {
                    return -1;
                }
                
                for (int i = 0; i < opcode_len; i++) {
                    if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                        return -1;
                    }
                }
            } else {
                /* 通用RFLAGS操作 */
                if (stmt->data.hw_flag_access.value) {
                    /* 写入RFLAGS: 先生成值到RAX，然后PUSH RAX; POPFQ */
                    
                    /* 生成值表达式到RAX */
                    if (mc_emit_expr(ctx, stmt->data.hw_flag_access.value) != 0) {
                        return -1;
                    }
                    
                    /* 生成 PUSH RAX; POPFQ */
                    opcode_len = hw_generate_flag_write(temp_opcodes);
                } else {
                    /* 读取RFLAGS: PUSHFQ; POP RAX */
                    opcode_len = hw_generate_flag_read(temp_opcodes);
                }
                
                if (opcode_len <= 0 || opcode_len > 16) {
                    return -1;
                }
                
                for (int i = 0; i < opcode_len; i++) {
                    if (mc_emit_u8(&ctx->code, temp_opcodes[i]) != 0) {
                        return -1;
                    }
                }
            }
            
            return 0;
        }

        case AST_HW_MORPH_BLOCK: {
            int j;
            if (!stmt->data.hw_morph_block.statements) return 0;
            for (j = 0; j < stmt->data.hw_morph_block.stmt_count; j++) {
                if (mc_emit_stmt(ctx, stmt->data.hw_morph_block.statements[j]) != 0) return -1;
            }
            return 0;
        }
        
        case AST_HW_REG_BINDING:
        case AST_HW_VOLATILE_VIEW:
        case AST_HW_GATE_FUNC:
        case AST_HW_VECTOR_TYPE:
            /* 这些硬件层节点在当前阶段不生成代码，仅用于类型检查 */
            return 0;

        /* =====================================================================
         * SD-8（不许静默）：本后端**没有实现**的语句种类。
         *
         * 它们此前一律落进 `default: return 0` —— 编译成功、产物里整段语句消失。
         * AethelOS Stage-1 的 5 个 `continue` 正是这样变成空操作的。现在每一条
         * 都是**编译期硬报错**并点名可用的替代写法，绝不静默。
         * （`asm{}`/`bytes{}` 只有旧文本汇编路径发射；本后端不产生它们。）
         * ===================================================================== */
        case AST_FOR_STMT:
            return mc_emit_for_stmt(ctx, stmt);
        case AST_SWITCH_STMT:
        case AST_SWITCH_CASE:
            mc_error(ctx, stmt, "'switch' is not implemented by this backend (SD-8: the "
                                "whole switch would be silently dropped); use `if`/`while`");
            return -1;
        case AST_MATCH_STMT:
            return mc_emit_match_stmt(ctx, stmt);
        case AST_GUARD_STMT:
            mc_error(ctx, stmt, "'guard' is not implemented by this backend (SD-8: the "
                                "guard and its else-branch would be silently dropped)");
            return -1;
        case AST_DEFER_STMT:
            mc_error(ctx, stmt, "'defer' is not implemented by this backend (SD-8: the "
                                "deferred block would never run)");
            return -1;
        case AST_ASM_BLOCK:
            mc_error(ctx, stmt, "inline `asm{...}` blocks are not emitted by this backend "
                                "(SD-8: the block would be silently dropped)");
            return -1;
        case AST_BYTES_BLOCK:
            mc_error(ctx, stmt, "inline `bytes{...}` blocks are not emitted by this backend "
                                "(SD-8: the bytes would be silently dropped)");
            return -1;
        case AST_SYS_BLOCK: {
            /* SD-8：`sys{...}` 在本后端此前**完全没有发射**（只有按 aarch64 名字命名的
             * 那个发射器里有一份），于是 WSYS 宿主原语调用的 `in_sys_block` 上下文
             * 从未建立 —— 块里的 `ntoskrnl/*` 调用不会被认成 IAT 导入调用，整块静默
             * 消失。这里补上与另一侧**完全相同**的实现。 */
            int saved_in_sys_block = ctx->in_sys_block;
            ctx->in_sys_block = 1;
            for (i = 0; i < stmt->data.sys_block.stmt_count; i++) {
                if (mc_emit_stmt(ctx, stmt->data.sys_block.statements[i]) != 0) {
                    ctx->in_sys_block = saved_in_sys_block;
                    return -1;
                }
            }
            ctx->in_sys_block = saved_in_sys_block;
            return 0;
        }

        default:
            return 0;
    }
}

static int mc_seed_function_params(McCtx *ctx, ASTNode *decl) {
    int i;
    if (!ctx || !decl || decl->type != AST_FUNC_DECL) return -1;
    for (i = 0; i < decl->data.func_decl.param_count; i++) {
        ASTNode *param = decl->data.func_decl.params ? decl->data.func_decl.params[i] : NULL;
        McSymbol sym;
        if (!param || param->type != AST_VAR_DECL || !param->data.var_decl.name) continue;
        if (mc_find_symbol(ctx->local_symbols, ctx->local_symbol_count, param->data.var_decl.name)) {
            continue;
        }
        memset(&sym, 0, sizeof(sym));
        sym.name = param->data.var_decl.name;
        sym.kind = MC_SYM_PARAM;
        sym.param_index = i;
        if (param->data.var_decl.type && param->data.var_decl.type->type == AST_TYPE) {
            sym.type_name = param->data.var_decl.type->data.type.name;
        }
        if (mc_add_local_symbol(ctx, &sym) != 0) return -1;
    }
    return 0;
}

/* Materialize parameter values into stable stack slots at function entry.
 * This avoids parameter aliasing bugs when hardware code later mutates
 * argument registers (rcx/rdx/r8/r9 etc.). */
static int mc_spill_function_params(McCtx *ctx) {
    size_t i;
    if (!ctx || (!mc_is_x64(ctx) && !mc_is_aarch64(ctx))) return 0;
    for (i = 0; i < ctx->local_symbol_count; i++) {
        McSymbol *sym = &ctx->local_symbols[i];
        if (!sym || sym->kind != MC_SYM_PARAM) continue;
        if (sym->stack_offset >= 0) return -1;

        if (mc_emit_mov_acc_arg(ctx, sym->param_index) != 0) return -1;
        sym->kind = MC_SYM_STACK;
        if (mc_emit_store_acc_to_stack(ctx, sym->stack_offset) != 0) return -1;
    }
    return 0;
}

/* Reserve stable stack slots for parameters before prologue emission.
 * This keeps stack layout deterministic and avoids per-parameter sub rsp,8. */
static int mc_plan_param_spills(McCtx *ctx) {
    size_t i;
    if (!ctx || (!mc_is_x64(ctx) && !mc_is_aarch64(ctx))) return 0;
    for (i = 0; i < ctx->local_symbol_count; i++) {
        McSymbol *sym = &ctx->local_symbols[i];
        if (!sym || sym->kind != MC_SYM_PARAM) continue;
        ctx->stack_allocated += 8;
        sym->stack_offset = -ctx->stack_allocated;
    }
    return 0;
}

static int mc_emit_function_a64(McCtx *ctx, ASTNode *decl) {
    const char *name;
    const char *gate_type;
    size_t start;
    uint64_t size;
    int needs_prologue_epilogue = 1;
    if (!ctx || !decl || decl->type != AST_FUNC_DECL) return -1;
    if (decl->data.func_decl.is_extern) return 0;
    name = decl->data.func_decl.name ? decl->data.func_decl.name : "unknown";
    start = ctx->code.size;
    ctx->current_func_start = start;
    ctx->label_count = 0;
    ctx->branch_count = 0;
    ctx->has_explicit_return = 0;
    /* SD-8: no loop is in scope at function entry. */
    ctx->break_label = -1;
    ctx->continue_label = -1;
    /* SD-1: record the declared return type before the body is emitted. */
    ctx->current_func_return_type =
        (decl->data.func_decl.return_type &&
         decl->data.func_decl.return_type->type == AST_TYPE)
            ? decl->data.func_decl.return_type->data.type.name
            : NULL;
    mc_reset_locals(ctx);
    gate_type = get_gate_type(decl);

    if (mc_seed_function_params(ctx, decl) != 0) return -1;
    /* The internal AArch64 call convention carries exactly one 8-byte register
     * (or one 8-byte stack slot) per parameter.  An aggregate parameter
     * declared by value therefore reaches the callee truncated to its first
     * 8 bytes -- previously silently, so e.g. `func f(c: UI/Color)` saw r/g but
     * not b/a.  Refuse the declaration rather than mis-compile it; the portable
     * spelling is `ptr<T>` plus `&value` at the call sites. */
    {
        int pi;
        for (pi = 0; pi < decl->data.func_decl.param_count; pi++) {
            ASTNode *param = decl->data.func_decl.params ? decl->data.func_decl.params[pi] : NULL;
            const char *ptype = NULL;
            McStructInfo *pst;
            int is_ptr = 0;
            if (!param || param->type != AST_VAR_DECL) continue;
            if (param->data.var_decl.type && param->data.var_decl.type->type == AST_TYPE)
                ptype = param->data.var_decl.type->data.type.name;
            if (!ptype) continue;
            pst = mc_a64_struct_from_type_text(ctx, ptype, &is_ptr);
            if (pst && !is_ptr) {
                mc_error(ctx, param,
                         "AArch64 internal calls carry one 8-byte register per argument, so "
                         "aggregate parameter '%s' of '%s' would only pass its first 8 bytes; "
                         "declare it as ptr<%s> and pass &value",
                         param->data.var_decl.name ? param->data.var_decl.name : "?",
                         name, ptype);
                return -1;
            }
        }
    }
    if (decl->data.func_decl.body && mc_plan_locals_in_stmt(ctx, decl->data.func_decl.body) != 0) return -1;
    if (mc_plan_param_spills(ctx) != 0) return -1;

    if (gate_type) {
        if (strcmp(gate_type, "naked") == 0 ||
            strcmp(gate_type, "rom") == 0 ||
            strcmp(gate_type, "syscall") == 0 ||
            strcmp(gate_type, "interrupt") == 0 ||
            strcmp(gate_type, "exception") == 0) {
            needs_prologue_epilogue = 0;
        }
    }

    if ((ctx->stack_allocated & 0xF) != 0) {
        ctx->stack_allocated = (ctx->stack_allocated + 15) & ~15;
    }
    ctx->planned_local_bytes = ctx->stack_allocated;

    if (needs_prologue_epilogue) {
        int bytes = ctx->planned_local_bytes;
        if (mc_emit_a64_insn(&ctx->code, A64_INSN_STP_FP_LR_PRE16) != 0) return -1;
        if (mc_emit_a64_insn(&ctx->code, A64_INSN_MOV_FP_SP) != 0) return -1;
        while (bytes > 0) {
            int chunk = bytes > 4095 ? 4095 : bytes;
            if (mc_emit_a64_insn(&ctx->code, a64_insn_sub_imm(31, 31, (uint16_t)chunk)) != 0) return -1;
            bytes -= chunk;
        }
        if (mc_spill_function_params(ctx) != 0) return -1;
    }

    if (decl->data.func_decl.body && mc_emit_stmt_a64(ctx, decl->data.func_decl.body) != 0) {
        return -1;
    }
    /* CR-1 backstop: a type name rejected while emitting this body (an invalid or
     * zero array length) must abort the function -- the mc_error() message is
     * already recorded and is what the top-level emitter reports. */
    if (ctx->type_name_error) return -1;
    if (mc_patch_branches(ctx) != 0) {
        return -1;
    }

    if (gate_type &&
        (strcmp(gate_type, "interrupt") == 0 ||
         strcmp(gate_type, "exception") == 0 ||
         strcmp(gate_type, "syscall") == 0)) {
        if (!ctx->has_explicit_return) {
            if (mc_emit_a64_insn(&ctx->code, A64_INSN_ERET) != 0) return -1;
        }
    } else if (needs_prologue_epilogue) {
        /* `has_explicit_return` only means "some path returned".
         * Standard functions still need a fallback epilogue for paths
         * that fall through after conditional early-returns.
         */
        if (mc_emit_mov_acc_imm(ctx, 0) != 0) return -1;
        if (mc_emit_epilogue(ctx) != 0) return -1;
    } else if (!ctx->has_explicit_return) {
        if (mc_emit_a64_insn(&ctx->code, A64_INSN_RET) != 0) return -1;
    }

    size = (uint64_t)(ctx->code.size - start);
    return mc_ctx_add_func(ctx, name, (uint64_t)start, size);
}

static int mc_emit_function(McCtx *ctx, ASTNode *decl) {
    const char *name;
    size_t start;
    uint64_t size;
    const char *gate_type;
    int needs_prologue_epilogue;
    
    if (!ctx || !decl || decl->type != AST_FUNC_DECL) return -1;
    if (mc_is_aarch64(ctx)) return mc_emit_function_a64(ctx, decl);
    if (decl->data.func_decl.is_extern) return 0;
    name = decl->data.func_decl.name ? decl->data.func_decl.name : "unknown";
    start = ctx->code.size;
    ctx->current_func_start = start;
    /* Assume the bare "called with a return address on the stack" state
     * (RSP % 16 == 8).  A framed function below restores 0. */
    ctx->func_rsp_parity = 1;
    ctx->label_count = 0;
    ctx->branch_count = 0;
    ctx->has_explicit_return = 0;
    /* SD-8: no loop is in scope at function entry. */
    ctx->break_label = -1;
    ctx->continue_label = -1;
    /* SD-1: record the declared return type before the body is emitted, so a
     * `return <narrow>` truncates to the declared width (closes the `Mem/LoadU32`
     * read 64 bits defect at its source). */
    ctx->current_func_return_type =
        (decl->data.func_decl.return_type &&
         decl->data.func_decl.return_type->type == AST_TYPE)
            ? decl->data.func_decl.return_type->data.type.name
            : NULL;
    mc_reset_locals(ctx);

    /* 修复：在编译函数体前预先注册该函数符号，使函数体内的 &self_func 取地址能正确查找到当前 start 偏移 */
    if (mc_ctx_add_func(ctx, name, (uint64_t)start, 0) != 0) return -1;

    ctx->pending_cs_valid = 0;
    ctx->pending_cs_selector = 0;
    gate_type = get_gate_type(decl);
    ctx->current_func_is_efi = 0;
    if ((gate_type && strcmp(gate_type, "efi") == 0) ||
        strcmp(name, "efi/main") == 0 ||
        strcmp(name, "efi_main") == 0) {
        ctx->current_func_is_efi = 1;
    }
    if (mc_seed_function_params(ctx, decl) != 0) return -1;
    if (decl->data.func_decl.body && mc_plan_locals_in_stmt(ctx, decl->data.func_decl.body) != 0) return -1;
    if (mc_plan_param_spills(ctx) != 0) return -1;
    if (ctx->target_format == FORMAT_WSYS && has_entry_decorator(decl)) {
        ctx->stack_allocated += 32; /* Microsoft x64 DriverEntry Shadow Space */
    }
    if (ctx->current_func_is_efi && mc_is_x64(ctx)) {
        size_t i;
        ctx->uefi_system_table_offset = 0;
        for (i = 0; i < ctx->local_symbol_count; i++) {
            McSymbol *sym = &ctx->local_symbols[i];
            if (!sym || sym->kind != MC_SYM_PARAM) continue;
            if (sym->param_index == 1) {
                ctx->uefi_system_table_offset = sym->stack_offset;
                break;
            }
        }
    }
    if (mc_is_x64(ctx) && (ctx->stack_allocated & 0xF) != 0) {
        ctx->stack_allocated = (ctx->stack_allocated + 15) & ~15;
    }
    ctx->planned_local_bytes = ctx->stack_allocated;
    
    /* 根据 gate_type 决定是否生成标准的函数序言/后续 */
    needs_prologue_epilogue = 1;
    
    if (gate_type) {
        /* 硬件门函数 - 工业级处理 */
        
        if (strcmp(gate_type, "naked") == 0) {
            /* @gate(type: \naked) - 完全无序言/后续 */
            needs_prologue_epilogue = 0;
        }
        else if (strcmp(gate_type, "rom") == 0) {
            /* @gate(type: \rom) - ROM固件入口，无序言/后续 */
            needs_prologue_epilogue = 0;
        }
        else if (strcmp(gate_type, "syscall") == 0) {
            /* @gate(type: \syscall) - 系统调用入口
             * 无标准序言，保留参数寄存器作为系统调用参数
             * SYSCALL 指令由用户代码在硬件块中调用
             */
            needs_prologue_epilogue = 0;
        }
        else if (strcmp(gate_type, "interrupt") == 0) {
            /* @gate(type: \interrupt) - 硬件中断处理
             * x86-64 中断门由硬件自动PUSHALL，所以这里不需要额外操作
             * 但需要特殊的后续：POPALL + IRETQ
             */
            needs_prologue_epilogue = 0;  /* 硬件自动处理 */
        }
        else if (strcmp(gate_type, "exception") == 0) {
            /* @gate(type: \exception) - 异常处理
             * 类似中断，硬件自动保存上下文
             */
            needs_prologue_epilogue = 0;
        }
        else if (strcmp(gate_type, "efi") == 0) {
            /* @gate(type: \efi) - EFI 应用入口
             * 遵循 x86-64 System V ABI
             */
            needs_prologue_epilogue = 1;  /* 保持标准序言 */
        }
    }
    if (ctx->target_format == FORMAT_ROM && ctx->machine_bits == 16 && strcmp(name, "rom/entry") == 0) {
        needs_prologue_epilogue = 0;
    }
    
    /* 生成函数序言 */
    if (ctx->machine_bits == 64) {
        /* push rbp turns the entry's 8 into 0; locals are rounded to 16, so a
         * framed body keeps RSP 16-byte aligned.  A frameless gate stays at 8. */
        ctx->func_rsp_parity = needs_prologue_epilogue ? 0 : 1;
    }
    if (needs_prologue_epilogue) {
        if (ctx->machine_bits == 16) {
            if (mc_emit_u8(&ctx->code, 0x55) != 0) return -1;         /* push bp */
            if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;         /* mov bp, sp */
            if (mc_emit_u8(&ctx->code, 0xE5) != 0) return -1;
            if (ctx->planned_local_bytes > 0) {
                if (ctx->planned_local_bytes <= 127) {
                    if (mc_emit_u8(&ctx->code, 0x83) != 0) return -1; /* sub sp, imm8 */
                    if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, (uint8_t)ctx->planned_local_bytes) != 0) return -1;
                } else {
                    if (mc_emit_u8(&ctx->code, 0x81) != 0) return -1; /* sub sp, imm16 */
                    if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1;
                    if (mc_emit_u16(&ctx->code, (uint16_t)ctx->planned_local_bytes) != 0) return -1;
                }
            }
        } else if (ctx->machine_bits == 32) {
            if (mc_emit_u8(&ctx->code, 0x55) != 0) return -1;         /* push ebp */
            if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;         /* mov ebp, esp */
            if (mc_emit_u8(&ctx->code, 0xE5) != 0) return -1;
            if (ctx->planned_local_bytes > 0) {
                if (ctx->planned_local_bytes <= 127) {
                    if (mc_emit_u8(&ctx->code, 0x83) != 0) return -1; /* sub esp, imm8 */
                    if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, (uint8_t)ctx->planned_local_bytes) != 0) return -1;
                } else {
                    if (mc_emit_u8(&ctx->code, 0x81) != 0) return -1; /* sub esp, imm32 */
                    if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1;
                    if (mc_emit_u32(&ctx->code, (uint32_t)ctx->planned_local_bytes) != 0) return -1;
                }
            }
        } else {
            if (mc_emit_u8(&ctx->code, 0x55) != 0) return -1;         /* push rbp */
            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;         /* REX.W */
            if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;         /* mov */
            if (mc_emit_u8(&ctx->code, 0xE5) != 0) return -1;         /* rbp, rsp */
            if (ctx->planned_local_bytes > 0) {
                if (ctx->planned_local_bytes <= 127) {
                    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* sub rsp, imm8 */
                    if (mc_emit_u8(&ctx->code, 0x83) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, (uint8_t)ctx->planned_local_bytes) != 0) return -1;
                } else {
                    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1; /* sub rsp, imm32 */
                    if (mc_emit_u8(&ctx->code, 0x81) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xEC) != 0) return -1;
                    if (mc_emit_u32(&ctx->code, (uint32_t)ctx->planned_local_bytes) != 0) return -1;
                }
            }
        }
    }

    /* UEFI entry uses Microsoft x64 ABI (rcx, rdx, r8, r9).
     * Internal machine-code path expects SysV-like mapping (rdi, rsi, rdx, rcx).
     * Bridge once at function entry for @gate(type:\efi) / efi_main.
     */
    if (ctx->current_func_is_efi && mc_is_x64(ctx)) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xCF) != 0) return -1; /* mov rdi, rcx */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xD6) != 0) return -1; /* mov rsi, rdx */
        if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC2) != 0) return -1; /* mov rdx, r8 */
        if (mc_emit_u8(&ctx->code, 0x4C) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xC9) != 0) return -1; /* mov rcx, r9 */
        if (mc_emit_u8(&ctx->code, 0x49) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xF7) != 0) return -1; /* mov r15, rsi */
    }
    if (ctx->target_format == FORMAT_WSYS && has_entry_decorator(decl) && mc_is_x64(ctx)) {
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xCF) != 0) return -1; /* mov rdi, rcx */
        if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x89) != 0 || mc_emit_u8(&ctx->code, 0xD6) != 0) return -1; /* mov rsi, rdx */
    }

    if (needs_prologue_epilogue) {
        if (mc_spill_function_params(ctx) != 0) return -1;
    }

    /* ------------------------------------------------------------------
     * R-24：中断/异常门必须**在任何调用之前**保存通用寄存器。
     *
     * 硬件只压中断帧（RIP/CS/RFLAGS[+error]），**不压 GPR**。不做这一步，
     * 门体里任何函数调用都会覆盖被中断代码的寄存器；等处理函数修好缺页、
     * iretq "重试"那条指令时，用的就是被踩烂的寄存器 —— T2.4 实测表现为一个
     * 按需分页的写操作把 0 写到了别处（`got=0x0 want=0x1234...`）。
     * 计划书 §4.3 原本就要求 15 个 GPR 的完整帧，这里补上。
     *
     * 顺序固定为 r15,r14,r13,r12,r11,r10,r9,r8,rbp,rdi,rsi,rdx,rcx,rbx,rax
     * （共 120 字节）。收尾逆序弹出，因此门体看到的 RSP 与以往一致地指向
     * "GPR 之下的硬件帧"；`iyabnormal/trap/entry` 的帧偏移随之 +120。
     * ------------------------------------------------------------------ */
    int gate_saves_gprs = 0;
    int gate_error_frame = 0;
    if (gate_type && (strcmp(gate_type, "interrupt") == 0 ||
                      strcmp(gate_type, "exception") == 0) &&
        get_gate_declares_frame(decl)) {
        static const uint8_t gate_push_bytes[15][2] = {
            {0x41, 0x57}, {0x41, 0x56}, {0x41, 0x55}, {0x41, 0x54},
            {0x41, 0x53}, {0x41, 0x52}, {0x41, 0x51}, {0x41, 0x50},
            {0x55},       {0x57},       {0x56},       {0x52},
            {0x51},       {0x53},       {0x50}
        };
        int gi;
        gate_saves_gprs = 1;
        gate_error_frame = get_gate_error_frame(decl);
        for (gi = 0; gi < 15; gi++) {
            if (mc_emit_u8(&ctx->code, gate_push_bytes[gi][0]) != 0) return -1;
            if (gate_push_bytes[gi][1] != 0) {
                if (mc_emit_u8(&ctx->code, gate_push_bytes[gi][1]) != 0) return -1;
            }
        }
    }

    /* 生成函数体 */
    if (decl->data.func_decl.body && mc_emit_stmt(ctx, decl->data.func_decl.body) != 0) return -1;

    /* CR-1 backstop: see mc_emit_function_a64.  A never-silent type error must not
     * be able to reach the artifact through a pure type-size query. */
    if (ctx->type_name_error) return -1;

    if (mc_patch_branches(ctx) != 0) return -1;

    /* 生成函数后续 */
    if (gate_type && (strcmp(gate_type, "interrupt") == 0 ||
                      strcmp(gate_type, "exception") == 0)) {
        if (!ctx->has_explicit_return) {
            /* 先逆序弹回 GPR，再（带错误码的向量）跳过错误码，最后 IRETQ。
             * 次序不能颠倒：GPR 在错误码之下。 */
            if (gate_saves_gprs) {
                static const uint8_t gate_pop_bytes[15][2] = {
                    {0x58},       {0x5B},       {0x59},       {0x5A},
                    {0x5E},       {0x5F},       {0x5D},       {0x41, 0x58},
                    {0x41, 0x59}, {0x41, 0x5A}, {0x41, 0x5B}, {0x41, 0x5C},
                    {0x41, 0x5D}, {0x41, 0x5E}, {0x41, 0x5F}
                };
                int pi;
                for (pi = 0; pi < 15; pi++) {
                    if (mc_emit_u8(&ctx->code, gate_pop_bytes[pi][0]) != 0) return -1;
                    if (gate_pop_bytes[pi][1] != 0) {
                        if (mc_emit_u8(&ctx->code, gate_pop_bytes[pi][1]) != 0) return -1;
                    }
                }
                if (gate_error_frame) {
                    /* add rsp, 8 */
                    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x83) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xC4) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x08) != 0) return -1;
                }
            }
            /* IRETQ: 48 CF */
            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0xCF) != 0) return -1;
        }
    }
    else if (gate_type && strcmp(gate_type, "syscall") == 0) {
        if (!ctx->has_explicit_return) {
            /* 系统调用后续：SYSRETQ 返回
             * SYSRETQ: 48 0F 07
             * RCX = 返回地址（用户 CS 中的 RIP）
             * 由用户代码设置（通常是硬件块中的指令）
             */
            if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x0F) != 0) return -1;
            if (mc_emit_u8(&ctx->code, 0x07) != 0) return -1;
        }
    }
    else if (gate_type && strcmp(gate_type, "rom") == 0) {
        /* ROM入口：无自动返回 */
    }
    else if (needs_prologue_epilogue) {
        /* `has_explicit_return` only records that at least one return exists.
         * Emit a fallback epilogue so non-returning paths do not fall through
         * into the next function body.
         */
        if (mc_emit_mov_acc_imm(ctx, 0) != 0) return -1;
        if (mc_emit_epilogue(ctx) != 0) return -1;
    }
    /* 如果是 naked 函数，用户代码必须自己处理返回 */

    size = (uint64_t)(ctx->code.size - start);
    
    /* 修复：函数体生成完毕后，更新已注册符号的实际 size */
    for (size_t k = 0; k < ctx->func_count; k++) {
        if (strcmp(ctx->funcs[k].name, name) == 0) {
            ctx->funcs[k].size = size;
            break;
        }
    }

    if (strcmp(name, "efi/main") == 0 || strcmp(name, "efi_main") == 0) {
        ctx->entry_point = (uint64_t)start;
    }
    ctx->current_func_is_efi = 0;
    return 0;
}

/* ---------------- 替换开始 ---------------- */
static uint32_t mc_find_or_add_extern_symbol(AETBGenerator *aetb, const char *name) {
    uint32_t i;
    if (!aetb || !name) return 0;
    for (i = 0; i < aetb->symbol_count; i++) {
        AETBSymbol *sym = &aetb->symbols[i];
        if (sym->name_offset + sym->name_length < aetb->strtab_size &&
            strcmp((const char *)&aetb->strtab[sym->name_offset], name) == 0) {
            return i;
        }
    }
    return aetb_gen_add_symbol(aetb, name, 1, 2, 0, 0, 0);
}
/* ---------------- 替换结束 ---------------- */

static int mc_resolve_calls(McCtx *ctx) {
    size_t i;
    uint64_t cast_stub_off = UINT64_MAX;
    if (!ctx) return -1;

    /* Legacy parser/codegen may leave cast<...>/ptr<...> as call targets.
       Materialize an identity-cast stub and redirect these calls to it. */
    for (i = 0; i < ctx->call_count; i++) {
        const char *tn = ctx->calls[i].target_name;
        if (!tn) continue;
        if (strcmp(tn, "cast") == 0 || strcmp(tn, "ptr") == 0 ||
            strncmp(tn, "cast<", 5) == 0 || strncmp(tn, "ptr<", 4) == 0) {
            if (cast_stub_off == UINT64_MAX) {
                cast_stub_off = (uint64_t)ctx->code.size;
                if (mc_is_aarch64(ctx)) {
                    if (mc_emit_a64_insn(&ctx->code, A64_INSN_RET) != 0) return -1;
                    if (mc_ctx_add_func(ctx, "__aethel_cast_identity", cast_stub_off, 4) != 0) return -1;
                } else {
                    /* mov rax, rdi; ret */
                    if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0x89) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xF8) != 0) return -1;
                    if (mc_emit_u8(&ctx->code, 0xC3) != 0) return -1;
                    if (mc_ctx_add_func(ctx, "__aethel_cast_identity", cast_stub_off, 4) != 0) return -1;
                }
            }
            break;
        }
    }

    for (i = 0; i < ctx->call_count; i++) {
        uint64_t target_off = 0;
        size_t rel_off = ctx->calls[i].rel_off;
        int rel_width = ctx->calls[i].rel_width;
        int64_t addend = (int64_t)rel_width;
        const char *target_name = ctx->calls[i].target_name;
        int is_cast_call = 0;

        if (target_name &&
            (strcmp(target_name, "cast") == 0 || strcmp(target_name, "ptr") == 0 ||
             strncmp(target_name, "cast<", 5) == 0 || strncmp(target_name, "ptr<", 4) == 0)) {
            is_cast_call = 1;
            target_off = cast_stub_off;
        }

        if (is_cast_call || mc_ctx_find_func(ctx, target_name, &target_off) == 0) {
            int64_t disp = (int64_t)target_off - (int64_t)(rel_off + (size_t)rel_width);
            if (rel_width == 26) {
                if (mc_patch_a64_b26(&ctx->code, rel_off, (int64_t)target_off) != 0) return -1;
            } else if (rel_width == 2) {
                if (disp < INT16_MIN || disp > INT16_MAX) return -1;
                if (mc_patch_rel16(&ctx->code, rel_off, (int16_t)disp) != 0) return -1;
            } else {
                if (disp < INT32_MIN || disp > INT32_MAX) return -1;
                if (mc_patch_rel32(&ctx->code, rel_off, (int32_t)disp) != 0) return -1;
            }
        } else {
            /*
             * 调用一个既不是已发射函数、也不是 cast/ptr 桩的目标 —— 这就是
             * "未定义函数"，必须报错（与 `&func` 路径同一把尺子，T2.0.3 / Q6）。
             *
             * 修复前这里会**静默**登记一个外部重定位然后继续。对自包含镜像
             * （kernel/rom/efi/bin/aki…）根本没有解析者，占位位移 `0` 被原样留下，
             * 于是 `call` 跳转到自己的**下一条指令**。
             *
             * 真实事故（HANDOVER R-30）：一处把函数名误写成 `g/...` 的调用
             * 编译通过（rc=0、无告警），使异常自测的恢复链跳到垃圾地址，
             * 表现为"RIP 变成刚读过的局部变量值"。这正是 R-16 的最坏一类：
             * 编译通过、运行期乱跳。同一份代码里 `&func` 的未定义早已报错，
             * 两条路径必须一致。
             *
             * 保留例外：EXE/WSYS 这类宿主目标确实存在由链接器/加载器解析的
             * 外部符号，故仍然登记外部重定位。
             */
            {
                McExternDecl *ext = codegen_runtime_find_extern(ctx->runtime, target_name);
                if (ext) {
                    CodegenHostLibrary *lib = codegen_runtime_find_library(ctx->runtime, ext->dylib);
                    if (ext->mode == 2 || (lib && lib->kind == 2)) {
                        CodegenHostExport *ex;
                        if (lib && lib->kind == 2 && ext->mode != 2) {
                            mc_error(ctx, NULL,
                                     "library '%s' is static; declare the call with "
                                     "`@link(static: \\%s, symbol: ...)`",
                                     ext->dylib, ext->dylib);
                            return -1;
                        }
                        size_t lib_index;
                        if (!lib) {
                            mc_error(ctx, NULL,
                                     "static symbol '%s' uses library '%s', but no `use` declaration "
                                     "registered that AECB static contract",
                                     target_name, ext->dylib);
                            return -1;
                        }
                        ex = codegen_library_find_export(lib, ext->symbol ? ext->symbol : ext->name);
                        if (!ex || !ex->has_offset) {
                            mc_error(ctx, NULL,
                                     "static symbol '%s' has no [StaticOffset/%s/%s] in its AECB",
                                     target_name, lib->logical ? lib->logical : "?", target_name);
                            return -1;
                        }
                        lib_index = (size_t)(lib - ctx->runtime->libraries);
                        if (codegen_runtime_add_static_call(ctx->runtime, (uint32_t)rel_off,
                                                            (uint32_t)rel_width,
                                                            (uint32_t)lib_index,
                                                            ex->offset) != 0) {
                            mc_error(ctx, NULL, "out of memory recording static call to '%s'", target_name);
                            return -1;
                        }
                        continue;
                    }
                    if (lib && lib->kind == 1) {
                        if (ext->mode == 2) {
                            mc_error(ctx, NULL,
                                     "library '%s' is dynamic; use `@link(dylib: ...)` or "
                                     "`@link(dll: ...)`, not static",
                                     ext->dylib);
                            return -1;
                        }
                        if (ctx->target_format == MC_TF_MACOS) {
                            if (codegen_runtime_add_call(ctx->runtime, (uint32_t)rel_off,
                                                         (uint32_t)rel_width,
                                                         ext->symbol, ext->dylib) != 0) {
                                mc_error(ctx, NULL, "out of memory recording host call to '%s'", target_name);
                                return -1;
                            }
                            continue;
                        }
                        if (ctx->target_format == FORMAT_EXE || ctx->target_format == FORMAT_WSYS) {
                            if (rel_width != 4 || rel_off == 0 || ctx->code.data == NULL) {
                                mc_error(ctx, NULL,
                                         "PE import call '%s' has no 4-byte call fixup",
                                         target_name);
                                return -1;
                            }
                            /* An `E8 rel32` call site is only 5 bytes while the
                             * required `FF 15 disp32` indirect call is 6.  Writing
                             * the 6-byte form here would overwrite the first byte
                             * of the next instruction (observed: the `push rax`
                             * comparing a DLL return value was eaten).  Windows
                             * DLL calls are emitted directly by
                             * mc_emit_pe_import_call; reaching this branch means
                             * some other call path bypassed it, so fail closed
                             * instead of silently corrupting the instruction
                             * stream. */
                            mc_error(ctx, NULL,
                                     "PE import call '%s' was emitted as a 5-byte E8 rel32; "
                                     "Windows DLL calls must use the direct 6-byte "
                                     "FF 15 emitter",
                                     target_name);
                            return -1;
                        }
                        if (ctx->target_format == MC_TF_AECB) {
                            mc_error(ctx, NULL,
                                     "AECB image calls dynamic symbol '%s'; use a [Static] blob "
                                     "or target --format macos/--format exe",
                                     target_name);
                            return -1;
                        }
                    }
                    if (ctx->target_format == MC_TF_MACOS) {
                        /* ABI-owned runtime libraries (System) need no `use`. */
                        if (codegen_runtime_add_call(ctx->runtime, (uint32_t)rel_off,
                                                     (uint32_t)rel_width,
                                                     ext->symbol, ext->dylib) != 0) {
                            mc_error(ctx, NULL, "out of memory recording host call to '%s'", target_name);
                            return -1;
                        }
                        continue;
                    }
                    if (ctx->target_format == FORMAT_EXE || ctx->target_format == FORMAT_WSYS) {
                        mc_error(ctx, NULL,
                                 "Windows extern '%s' is not bound: add `use \"%s\"` with an "
                                 "AECB [Dll/%s] declaration, or use an explicit @link(dll: ...)",
                                 target_name, ext->dylib ? ext->dylib : "?", ext->dylib ? ext->dylib : "?");
                        return -1;
                    }
                }
            }
            if (ctx->target_format == MC_TF_AECB) {
                mc_error(ctx, NULL,
                         "AECB image calls undefined symbol '%s'; external host imports "
                         "are not implemented for aecb yet (use a syscall ABI)",
                         target_name);
                return -1;
            }
            if (ctx->target_format == MC_TF_MACOS) {
                McExternDecl *ext = codegen_runtime_find_extern(ctx->runtime, target_name);
                if (!ext) {
                    mc_error(ctx, NULL,
                             "Undefined host symbol '%s' called; declare it with "
                             "`@link(dylib: \\System, symbol: \\%s) extern func ...`",
                             target_name, target_name);
                    return -1;
                }
                if (codegen_runtime_add_call(ctx->runtime, (uint32_t)rel_off,
                                             (uint32_t)rel_width,
                                             ext->symbol, ext->dylib) != 0) {
                    mc_error(ctx, NULL, "out of memory recording host call to '%s'", target_name);
                    return -1;
                }
            } else if (ctx->target_format == FORMAT_EXE || ctx->target_format == FORMAT_WSYS) {
                uint32_t sym_idx = mc_find_or_add_extern_symbol(ctx->aetb, target_name);
                if (mc_is_aarch64(ctx)) {
                    /* 动态向 AETB 编织器中追加 AArch64 R_AARCH64_CALL26 类型的绝对外部重定位条目，彻底消除 MVP 限制 */
                    aetb_gen_add_relocation_ex(ctx->aetb, rel_off, sym_idx, 26u, (int16_t)(-addend));
                } else {
                    /* call rel32 uses target - (P + 4); linker formula is S - P + A, so A = -4 */
                    aetb_gen_add_relocation_ex(ctx->aetb, rel_off, sym_idx, RELOC_PC32, (int16_t)(-addend));
                }
            } else {
                /* E-0.2: a misspelled EightCC intent (or a misspelled ABI constant
                 * used as a call) must point at the closest legal item.  Without
                 * this, `Hdw/PiooB(0x60)` would only say "undefined function" and
                 * the author could not tell a typo from a missing module. */
                int suggest_distance = 0;
                const char *suggest = abi_nearest_name(target_name, &suggest_distance);
                if (suggest) {
                    mc_error(ctx, NULL,
                             "Undefined function '%s' called -- closest legal ICC/ABI item is "
                             "'%s' (edit distance %d). A legal EightCC intent is spelled "
                             "`Domain/VerbA` and compiles to one ICC call.",
                             target_name, suggest, suggest_distance);
                } else {
                    mc_error(ctx, NULL,
                             "Undefined function '%s' called (no such function is emitted; "
                             "check for a typo such as a 'g/' namespace prefix)",
                             target_name);
                }
                return -1;
            }
        }
    }
    return 0;
}

static void mc_ctx_free(McCtx *ctx) {
    size_t i;
    if (!ctx) return;
    free(ctx->code.data);
    free(ctx->truth.data);        /* 新增：释放真理缓冲区 */
    free(ctx->truth_fixups);      /* 新增：释放修复表 */
    for (i = 0; i < ctx->func_count; i++) free(ctx->funcs[i].name);
    for (i = 0; i < ctx->func_addr_fixup_count; i++) free(ctx->func_addr_fixups[i].target_name);
    free(ctx->func_addr_fixups);
    for (i = 0; i < ctx->call_count; i++) free(ctx->calls[i].target_name);
    free(ctx->funcs);
    free(ctx->calls);
    free(ctx->labels);
    free(ctx->branches);
    for (i = 0; i < ctx->local_symbol_count; i++) free(ctx->local_symbols[i].name);
    for (i = 0; i < ctx->local_symbol_count; i++) free(ctx->local_symbols[i].type_name);
    free(ctx->local_symbols);
    for (i = 0; i < ctx->const_symbol_count; i++) free(ctx->const_symbols[i].name);
    for (i = 0; i < ctx->const_symbol_count; i++) free(ctx->const_symbols[i].type_name);
    free(ctx->const_symbols);
    for (i = 0; i < ctx->global_symbol_count; i++) free(ctx->global_symbols[i].name);
    for (i = 0; i < ctx->global_symbol_count; i++) free(ctx->global_symbols[i].type_name);
    free(ctx->global_symbols);
    for (i = 0; i < ctx->struct_count; i++) {
        size_t j;
        free(ctx->structs[i].name);
        for (j = 0; j < ctx->structs[i].field_count; j++) {
            free(ctx->structs[i].fields[j].name);
            free(ctx->structs[i].fields[j].type_name);
        }
        free(ctx->structs[i].fields);
    }
    free(ctx->structs);
    for (i = 0; i < ctx->func_sig_count; i++) free((void *)ctx->func_sigs[i].param_types);
    free(ctx->func_sigs);
    memset(ctx, 0, sizeof(*ctx));
}

/* Decode a compile-time constant's stored bits into a double, using the class
 * the constant was declared with (raw bits are already IEEE-754 for floats). */
static int mc_const_bits_to_double(McScalarClass cls, uint64_t bits, double *out) {
    if (!out) return -1;
    if (cls == MC_SC_F64) {
        memcpy(out, &bits, sizeof(*out));
        return 0;
    }
    if (cls == MC_SC_F32) {
        uint32_t b = (uint32_t)bits;
        float f;
        memcpy(&f, &b, sizeof(f));
        *out = (double)f;
        return 0;
    }
    if (cls == MC_SC_SINT) {
        *out = (double)(int64_t)bits;
        return 0;
    }
    *out = (double)bits;
    return 0;
}

static uint64_t mc_double_to_const_bits(double d) {
    uint64_t u;
    memcpy(&u, &d, sizeof(u));
    return u;
}

static uint64_t mc_float_to_const_bits(double d) {
    float f = (float)d;
    uint32_t b;
    memcpy(&b, &f, sizeof(b));
    return (uint64_t)b;
}

/* Truncate a compile-time integer to the named integer width, extending it the
 * way the runtime would (sign-extend for Int*, zero-extend for UInt*). */
static uint64_t mc_const_truncate_for_type(uint64_t v, const char *type_name) {
    char buf[128];
    const char *t;
    if (!type_name) return v;
    t = mc_unwrap_type_text(type_name, buf, sizeof(buf));
    if (!t) return v;
    if (strcmp(t, "Int8") == 0 || strcmp(t, "i8") == 0) return (uint64_t)(int64_t)(int8_t)v;
    if (strcmp(t, "Int16") == 0 || strcmp(t, "i16") == 0) return (uint64_t)(int64_t)(int16_t)v;
    if (strcmp(t, "Int32") == 0 || strcmp(t, "i32") == 0) return (uint64_t)(int64_t)(int32_t)v;
    if (strcmp(t, "UInt8") == 0 || strcmp(t, "u8") == 0) return (uint64_t)(uint8_t)v;
    if (strcmp(t, "UInt16") == 0 || strcmp(t, "u16") == 0) return (uint64_t)(uint16_t)v;
    if (strcmp(t, "UInt32") == 0 || strcmp(t, "u32") == 0) return (uint64_t)(uint32_t)v;
    return v;
}

/* Re-represent a compile-time value (stored as raw bits) in the declared type's
 * storage format.  Without this a `Float` (binary32) global/const was initialised
 * with the *binary64* bit pattern of its literal: the reader then took the low
 * 32 bits of that double, which are zero for 2.5 (0x4004000000000000). */
static uint64_t mc_const_coerce_bits(uint64_t value, McScalarClass from, const char *type_name) {
    McScalarClass to;
    if (!type_name) return value;
    to = mc_scalar_class_from_type_name(type_name);
    if (to == MC_SC_F32) {
        if (from == MC_SC_F32) return value & 0xFFFFFFFFull;
        {
            double d;
            if (from == MC_SC_F64) {
                memcpy(&d, &value, sizeof(d));
            } else if (from == MC_SC_SINT) {
                d = (double)(int64_t)value;
            } else {
                d = (double)value;
            }
            return mc_float_to_const_bits(d);
        }
    }
    if (to == MC_SC_F64) {
        if (from == MC_SC_F64) return value;
        if (from == MC_SC_F32) {
            uint32_t b = (uint32_t)value;
            float f;
            memcpy(&f, &b, sizeof(f));
            return mc_double_to_const_bits((double)f);
        }
        if (from == MC_SC_SINT) return mc_double_to_const_bits((double)(int64_t)value);
        return mc_double_to_const_bits((double)value);
    }
    if (to == MC_SC_BOOL) return value ? 1u : 0u;
    if (to == MC_SC_SINT || to == MC_SC_UINT) return mc_const_truncate_for_type(value, type_name);
    return value;
}

static int mc_eval_const_expr(McCtx *ctx, ASTNode *expr, uint64_t *out) {
    uint64_t l, r;
    if (!ctx || !expr || !out) return -1;
    switch (expr->type) {
        case AST_LITERAL:
            if (expr->data.literal.is_float) {
                *out = mc_double_to_const_bits(expr->data.literal.value.float_value);
                return 0;
            }
            *out = (uint64_t)expr->data.literal.value.int_value;
            return 0;
        case AST_IDENT: {
            McSymbol *sym = mc_find_symbol(ctx->const_symbols, ctx->const_symbol_count, expr->data.ident.name);
            if (sym && sym->kind == MC_SYM_CONST) {
                *out = sym->const_value;
                return 0;
            }
            /* E-0.3: fall back to the built-in ABI table so an ABI constant is a
             * compile-time constant even with `--no-abi-prelude`. */
            if (expr->data.ident.name) {
                const AbiConstant *abi = abi_constant_lookup(expr->data.ident.name);
                if (abi) {
                    *out = abi->value;
                    return 0;
                }
                {
                    const AbiEightCC *icc = abi_eightcc_lookup(expr->data.ident.name);
                    if (icc) {
                        *out = icc->immediate;
                        return 0;
                    }
                }
            }
            return -1;
        }
        case AST_UNARY_OP: {
            const char *op = expr->data.unary_op.op;
            McScalarClass cls;
            if (!op || !expr->data.unary_op.operand) return -1;
            if (mc_eval_const_expr(ctx, expr->data.unary_op.operand, &l) != 0) return -1;
            cls = mc_expr_scalar_class(ctx, expr->data.unary_op.operand);
            if (strcmp(op, "-") == 0) {
                if (cls == MC_SC_F32 || cls == MC_SC_F64) {
                    double d;
                    if (mc_const_bits_to_double(cls, l, &d) != 0) return -1;
                    d = -d;
                    *out = (cls == MC_SC_F32) ? mc_float_to_const_bits(d)
                                              : mc_double_to_const_bits(d);
                    return 0;
                }
                *out = (uint64_t)(-(int64_t)l);
                return 0;
            }
            if (strcmp(op, "+") == 0) {
                *out = l;
                return 0;
            }
            if (strcmp(op, "~") == 0) {
                if (cls == MC_SC_F32 || cls == MC_SC_F64) return -1;   /* not a float op */
                *out = ~l;
                return 0;
            }
            if (strcmp(op, "!") == 0) {
                if (cls == MC_SC_F32 || cls == MC_SC_F64) {
                    double d;
                    if (mc_const_bits_to_double(cls, l, &d) != 0) return -1;
                    *out = (d == 0.0) ? 1u : 0u;   /* NaN is truthy */
                    return 0;
                }
                *out = (l == 0) ? 1u : 0u;
                return 0;
            }
            return -1;
        }
        case AST_TYPECAST: {
            const char *tgt = NULL;
            McScalarClass from, to;
            if (!expr->data.typecast.target_type ||
                expr->data.typecast.target_type->type != AST_TYPE) {
                return mc_eval_const_expr(ctx, expr->data.typecast.expr, out);
            }
            tgt = expr->data.typecast.target_type->data.type.name;
            from = mc_expr_scalar_class(ctx, expr->data.typecast.expr);
            if (mc_eval_const_expr(ctx, expr->data.typecast.expr, &l) != 0) return -1;
            to = mc_scalar_class_from_type_name(tgt);
            if (to == MC_SC_F64) {
                if (from == MC_SC_F32 || from == MC_SC_F64) {
                    double d;
                    if (mc_const_bits_to_double(from, l, &d) != 0) return -1;
                    *out = mc_double_to_const_bits(d);
                } else if (from == MC_SC_SINT) {
                    *out = mc_double_to_const_bits((double)(int64_t)l);
                } else {
                    *out = mc_double_to_const_bits((double)l);
                }
                return 0;
            }
            if (to == MC_SC_F32) {
                if (from == MC_SC_F32 || from == MC_SC_F64) {
                    double d;
                    if (mc_const_bits_to_double(from, l, &d) != 0) return -1;
                    *out = mc_float_to_const_bits(d);
                } else if (from == MC_SC_SINT) {
                    *out = mc_float_to_const_bits((double)(int64_t)l);
                } else {
                    *out = mc_float_to_const_bits((double)l);
                }
                return 0;
            }
            if (to == MC_SC_BOOL) {
                if (from == MC_SC_F32 || from == MC_SC_F64) {
                    double d;
                    if (mc_const_bits_to_double(from, l, &d) != 0) return -1;
                    *out = (d == 0.0) ? 0u : 1u;
                } else {
                    *out = (l == 0) ? 0u : 1u;
                }
                return 0;
            }
            if (to == MC_SC_SINT || to == MC_SC_UINT) {
                if (from == MC_SC_F32 || from == MC_SC_F64) {
                    double d;
                    if (mc_const_bits_to_double(from, l, &d) != 0) return -1;
                    *out = (to == MC_SC_SINT) ? (uint64_t)(int64_t)d : (uint64_t)d;
                    return 0;
                }
                *out = mc_const_truncate_for_type(l, tgt);
                return 0;
            }
            *out = l;
            return 0;
        }
        case AST_BINARY_OP: {
            const char *op = expr->data.binary_op.op;
            McScalarClass lc, rc;
            int is_fp;
            if (!op) return -1;
            lc = mc_expr_scalar_class(ctx, expr->data.binary_op.left);
            rc = mc_expr_scalar_class(ctx, expr->data.binary_op.right);
            is_fp = (lc == MC_SC_F32 || lc == MC_SC_F64 || rc == MC_SC_F32 || rc == MC_SC_F64);
            if (mc_eval_const_expr(ctx, expr->data.binary_op.left, &l) != 0) return -1;
            if (mc_eval_const_expr(ctx, expr->data.binary_op.right, &r) != 0) return -1;

            if (is_fp) {
                double dl, dr;
                int res32 = (lc != MC_SC_F64 && rc != MC_SC_F64);
                if (mc_const_bits_to_double(lc, l, &dl) != 0) return -1;
                if (mc_const_bits_to_double(rc, r, &dr) != 0) return -1;
                if (strcmp(op, "+") == 0 || strcmp(op, "-") == 0 ||
                    strcmp(op, "*") == 0 || strcmp(op, "÷") == 0 || strcmp(op, "/") == 0) {
                    double v;
                    if (strcmp(op, "+") == 0) v = dl + dr;
                    else if (strcmp(op, "-") == 0) v = dl - dr;
                    else if (strcmp(op, "*") == 0) v = dl * dr;
                    else {
                        if (dr == 0.0) return -1;   /* division by zero is not a value */
                        v = dl / dr;
                    }
                    *out = res32 ? mc_float_to_const_bits(v) : mc_double_to_const_bits(v);
                    return 0;
                }
                if (strcmp(op, "==") == 0) { *out = (dl == dr) ? 1u : 0u; return 0; }
                if (strcmp(op, "!=") == 0) { *out = (dl != dr) ? 1u : 0u; return 0; }
                if (strcmp(op, "<") == 0) { *out = (dl < dr) ? 1u : 0u; return 0; }
                if (strcmp(op, "<=") == 0) { *out = (dl <= dr) ? 1u : 0u; return 0; }
                if (strcmp(op, ">") == 0) { *out = (dl > dr) ? 1u : 0u; return 0; }
                if (strcmp(op, ">=") == 0) { *out = (dl >= dr) ? 1u : 0u; return 0; }
                if (strcmp(op, "??") == 0) {
                    /* nil is 0; for a float that is 0.0 (bit zero) */
                    int lzero = (mc_const_bits_to_double(lc, l, &dl) == 0 && dl == 0.0);
                    *out = lzero ? r : l;
                    return 0;
                }
                return -1;
            }

            if (strcmp(op, "??") == 0) { *out = (l != 0) ? l : r; return 0; }
            if (strcmp(op, "&&") == 0) { *out = (l != 0 && r != 0) ? 1u : 0u; return 0; }
            if (strcmp(op, "||") == 0) { *out = (l != 0 || r != 0) ? 1u : 0u; return 0; }
            if (strcmp(op, "==") == 0) { *out = (l == r) ? 1u : 0u; return 0; }
            if (strcmp(op, "!=") == 0) { *out = (l != r) ? 1u : 0u; return 0; }
            {
                int is_signed = mc_scalar_op_signedness(lc, rc);
                if (strcmp(op, "+") == 0) { *out = l + r; return 0; }
                if (strcmp(op, "-") == 0) { *out = l - r; return 0; }
                if (strcmp(op, "*") == 0) { *out = l * r; return 0; }
                if (strcmp(op, "÷") == 0 || strcmp(op, "/") == 0) {
                    if (r == 0) return -1;
                    *out = is_signed ? (uint64_t)((int64_t)l / (int64_t)r) : (l / r);
                    return 0;
                }
                if (strcmp(op, "%") == 0) {
                    if (r == 0) return -1;
                    *out = is_signed ? (uint64_t)((int64_t)l % (int64_t)r) : (l % r);
                    return 0;
                }
                if (strcmp(op, "|") == 0) { *out = l | r; return 0; }
                if (strcmp(op, "&") == 0) { *out = l & r; return 0; }
                if (strcmp(op, "^") == 0) { *out = l ^ r; return 0; }
                if (strcmp(op, "<<") == 0) { *out = l << (r & 63); return 0; }
                if (strcmp(op, ">>") == 0) {
                    *out = is_signed ? (uint64_t)((int64_t)l >> (r & 63)) : (l >> (r & 63));
                    return 0;
                }
                if (strcmp(op, "<") == 0) {
                    *out = is_signed ? (((int64_t)l < (int64_t)r) ? 1u : 0u)
                                     : ((l < r) ? 1u : 0u);
                    return 0;
                }
                if (strcmp(op, "<=") == 0) {
                    *out = is_signed ? (((int64_t)l <= (int64_t)r) ? 1u : 0u)
                                     : ((l <= r) ? 1u : 0u);
                    return 0;
                }
                if (strcmp(op, ">") == 0) {
                    *out = is_signed ? (((int64_t)l > (int64_t)r) ? 1u : 0u)
                                     : ((l > r) ? 1u : 0u);
                    return 0;
                }
                if (strcmp(op, ">=") == 0) {
                    *out = is_signed ? (((int64_t)l >= (int64_t)r) ? 1u : 0u)
                                     : ((l >= r) ? 1u : 0u);
                    return 0;
                }
            }
            return -1;
        }
        default:
            return -1;
    }
}

/* CR-6: the old `mc_strip_cast_prefix` lived here -- an unused helper that
 * stripped `cast<`/`>` from a type name by hand.  It was never wired in,
 * and the balanced replacement (`mc_unwrap_type_text`) is now used by
 * mc_type_size_from_name, mc_ptr_elem_size_from_type and
 * mc_deref_scalar_width.  Removed so there is exactly one spelling rule. */

CodeGenerator* codegen_create(FILE *output) {
    CodeGenerator *gen = malloc(sizeof(CodeGenerator));
    if (!gen) return NULL;
    gen->output = output;
    gen->label_count = 0;
    gen->var_offset = 0;
    gen->machine_bits = 64;
    gen->target_isa = "x86_64";
    gen->target_format = 0;
    gen->use_uefi = 0;
    gen->use_syscall = 1;
    gen->in_hardware_block = 0;
    gen->emit_assembly = 0;
    gen->entry_point_name = NULL;
    gen->abi_profile = NULL;
    gen->runtime = codegen_runtime_create();
    if (!gen->runtime) {
        free(gen);
        return NULL;
    }
    strcpy(gen->error, "");
    gen->error_count = 0;
    memset(gen->errors, 0, sizeof(gen->errors));  /* 初始化错误历史 */
    return gen;
}

void codegen_set_abi_profile(CodeGenerator *gen, const AetheliumAbiProfile *abi) {
    if (!gen) return;
    gen->abi_profile = abi;
    if (gen->runtime) gen->runtime->abi = abi;
}

int codegen_set_target(CodeGenerator *gen, const char *isa, int machine_bits) {
    if (!gen || !isa) return -1;
    if (!(machine_bits == 16 || machine_bits == 32 || machine_bits == 64)) return -1;
    if (strcmp(isa, "x86") != 0 && strcmp(isa, "x86_64") != 0 && strcmp(isa, "aarch64") != 0) return -1;
    if (strcmp(isa, "x86_64") == 0 && machine_bits != 64) return -1;
    if (strcmp(isa, "aarch64") == 0 && machine_bits != 64) return -1;
    gen->target_isa = isa;
    gen->machine_bits = machine_bits;
    return 0;
}

void codegen_destroy(CodeGenerator *gen) {
    if (!gen) return;
    codegen_runtime_free(gen->runtime);
    gen->runtime = NULL;
    free(gen);
}

/* --- 死代码消除：AST 调用图追踪 --- */
static void trace_calls(ASTNode *prog, ASTNode *node, int *reachable_flags);

static void trace_mark_function_reachable(ASTNode *prog, const char *callee, int *reachable_flags) {
    int i;
    int fallback_idx = -1;
    if (!prog || !callee || !reachable_flags) return;
    for (i = 0; i < prog->data.program.decl_count; i++) {
        ASTNode *decl = prog->data.program.declarations[i];
        if (!decl || decl->type != AST_FUNC_DECL || !decl->data.func_decl.name) continue;
        if (strcmp(decl->data.func_decl.name, callee) == 0) {
            if (!decl->data.func_decl.is_extern) {
                if (!reachable_flags[i]) {
                    reachable_flags[i] = 1;
                    trace_calls(prog, decl->data.func_decl.body, reachable_flags);
                }
                return;
            }
            if (fallback_idx < 0) {
                fallback_idx = i;
            }
        }
    }

    if (fallback_idx >= 0 && !reachable_flags[fallback_idx]) {
        reachable_flags[fallback_idx] = 1;
        trace_calls(prog, prog->data.program.declarations[fallback_idx]->data.func_decl.body, reachable_flags);
    }
}

static void trace_calls(ASTNode *prog, ASTNode *node, int *reachable_flags) {
    if (!node) return;
    switch (node->type) {
        case AST_BLOCK:
            for (int i=0; i<node->data.block.stmt_count; i++)
                trace_calls(prog, node->data.block.statements[i], reachable_flags);
            break;
        case AST_IF_STMT:
            trace_calls(prog, node->data.if_stmt.condition, reachable_flags);
            trace_calls(prog, node->data.if_stmt.then_branch, reachable_flags);
            trace_calls(prog, node->data.if_stmt.else_branch, reachable_flags);
            break;
        case AST_WHILE_STMT:
            trace_calls(prog, node->data.while_stmt.condition, reachable_flags);
            trace_calls(prog, node->data.while_stmt.body, reachable_flags);
            break;
        case AST_FOR_STMT:
            trace_calls(prog, node->data.for_stmt.iterable, reachable_flags);
            trace_calls(prog, node->data.for_stmt.body, reachable_flags);
            break;
        case AST_MATCH_STMT:
            trace_calls(prog, node->data.match_stmt.expr, reachable_flags);
            for (int i=0; i<node->data.match_stmt.case_count; i++)
                trace_calls(prog, node->data.match_stmt.cases[i], reachable_flags);
            trace_calls(prog, node->data.match_stmt.default_case, reachable_flags);
            break;
        case AST_SWITCH_STMT:
            trace_calls(prog, node->data.switch_stmt.expr, reachable_flags);
            for (int i=0; i<node->data.switch_stmt.case_count; i++)
                trace_calls(prog, node->data.switch_stmt.cases[i], reachable_flags);
            trace_calls(prog, node->data.switch_stmt.default_case, reachable_flags);
            break;
        case AST_SWITCH_CASE:
            for (int i=0; i<node->data.switch_case.value_count; i++)
                trace_calls(prog, node->data.switch_case.values[i], reachable_flags);
            for (int i=0; i<node->data.switch_case.stmt_count; i++)
                trace_calls(prog, node->data.switch_case.statements[i], reachable_flags);
            break;
        case AST_CASE_CLAUSE:
            trace_calls(prog, node->data.case_clause.pattern, reachable_flags);
            for (int i=0; i<node->data.case_clause.stmt_count; i++)
                trace_calls(prog, node->data.case_clause.statements[i], reachable_flags);
            break;
        case AST_DEFER_STMT:
            trace_calls(prog, node->data.defer_stmt.body, reachable_flags);
            break;
        /* === 新增：DCE 遍历对 break/continue 节点的兼容 === */
        case AST_BREAK_STMT:
        case AST_CONTINUE_STMT:
            break;
        case AST_GUARD_STMT:
            trace_calls(prog, node->data.guard_stmt.condition, reachable_flags);
            trace_calls(prog, node->data.guard_stmt.binding_expr, reachable_flags);
            trace_calls(prog, node->data.guard_stmt.else_branch, reachable_flags);
            break;
        case AST_RETURN_STMT:
            trace_calls(prog, node->data.return_stmt.value, reachable_flags);
            break;
        case AST_EXPR_STMT:
            trace_calls(prog, node->data.assignment.left, reachable_flags);
            break;
        case AST_VAR_DECL:
            trace_calls(prog, node->data.var_decl.init, reachable_flags);
            break;
        case AST_PBIT_DECL:
            trace_calls(prog, node->data.pbit_decl.start_expr, reachable_flags);
            trace_calls(prog, node->data.pbit_decl.end_expr, reachable_flags);
            break;
        case AST_PBIT_SLICE:
            trace_calls(prog, node->data.pbit_slice.object, reachable_flags);
            trace_calls(prog, node->data.pbit_slice.start_offset, reachable_flags);
            trace_calls(prog, node->data.pbit_slice.end_offset, reachable_flags);
            break;
        case AST_ASSIGNMENT:
            trace_calls(prog, node->data.assignment.left, reachable_flags);
            trace_calls(prog, node->data.assignment.right, reachable_flags);
            break;
        case AST_BINARY_OP:
            trace_calls(prog, node->data.binary_op.left, reachable_flags);
            trace_calls(prog, node->data.binary_op.right, reachable_flags);
            break;
        case AST_UNARY_OP:
            trace_calls(prog, node->data.unary_op.operand, reachable_flags);
            break;
            
        /* ====== 新增：处理函数指针/标识符的引用 ====== */
        case AST_IDENT:
            if (node->data.ident.name) {
                /* 保守的 DCE 策略：如果一个变量标识符的名称刚好匹配了某个函数名
                 * (例如被 as u64 强转作为中断回调)，则将其标记为可达 */
                trace_mark_function_reachable(prog, node->data.ident.name, reachable_flags);
            }
            break;
        /* ========================================= */
        case AST_CALL: {
            if (node->data.call.func && node->data.call.func->type == AST_IDENT && node->data.call.func->data.ident.name) {
                const char *callee = node->data.call.func->data.ident.name;
                trace_mark_function_reachable(prog, callee, reachable_flags);
            }
            for (int i=0; i<node->data.call.arg_count; i++)
                trace_calls(prog, node->data.call.args[i], reachable_flags);
            break;
        }
        case AST_ACCESS:
            trace_calls(prog, node->data.access.object, reachable_flags);
            trace_calls(prog, node->data.access.index_expr, reachable_flags);
            break;
        case AST_ARRAY_LITERAL:
            for (int i=0; i<node->data.array_literal.element_count; i++)
                trace_calls(prog, node->data.array_literal.elements[i], reachable_flags);
            break;
        case AST_RANGE:
            trace_calls(prog, node->data.range.start, reachable_flags);
            trace_calls(prog, node->data.range.end, reachable_flags);
            break;
        case AST_CLOSURE:
            trace_calls(prog, node->data.closure.body, reachable_flags);
            break;
        case AST_FORCE_UNWRAP:
            trace_calls(prog, node->data.force_unwrap.operand, reachable_flags);
            break;
        case AST_TUPLE_LITERAL:
            for (int i=0; i<node->data.tuple_literal.element_count; i++)
                trace_calls(prog, node->data.tuple_literal.elements[i], reachable_flags);
            break;
        case AST_REFERENCE:
            if (node->data.reference.operand &&
                node->data.reference.operand->type == AST_IDENT &&
                node->data.reference.operand->data.ident.name) {
                trace_mark_function_reachable(prog,
                                             node->data.reference.operand->data.ident.name,
                                             reachable_flags);
            }
            trace_calls(prog, node->data.reference.operand, reachable_flags);
            break;
        case AST_TYPECAST:
            trace_calls(prog, node->data.typecast.expr, reachable_flags);
            break;
        case AST_METAL_BLOCK:
            for (int i=0; i<node->data.metal_block.stmt_count; i++)
                trace_calls(prog, node->data.metal_block.statements[i], reachable_flags);
            break;
        case AST_HW_BLOCK:
            for (int i=0; i<node->data.hw_block.stmt_count; i++)
                trace_calls(prog, node->data.hw_block.statements[i], reachable_flags);
            break;
        case AST_WIN_BLOCK:
            for (int i=0; i<node->data.win_block.stmt_count; i++)
                trace_calls(prog, node->data.win_block.statements[i], reachable_flags);
            break;
        case AST_SYS_BLOCK:
            for (int i=0; i<node->data.sys_block.stmt_count; i++)
                trace_calls(prog, node->data.sys_block.statements[i], reachable_flags);
            break;
        case AST_HW_PORT_IO:
            trace_calls(prog, node->data.hw_port_io.operand, reachable_flags);
            break;
        case AST_HW_VOLATILE_VIEW:
            trace_calls(prog, node->data.hw_volatile_view.base_address, reachable_flags);
            break;
        case AST_HW_MORPH_BLOCK:
            for (int i=0; i<node->data.hw_morph_block.stmt_count; i++)
                trace_calls(prog, node->data.hw_morph_block.statements[i], reachable_flags);
            break;
        case AST_HW_ISA_CALL:
            for (int i=0; i<node->data.hw_isa_call.operand_count; i++)
                trace_calls(prog, node->data.hw_isa_call.operands[i], reachable_flags);
            break;
        case AST_HW_CONTROL_REG:
            trace_calls(prog, node->data.hw_control_reg.value, reachable_flags);
            break;
        case AST_HW_FLAG_ACCESS:
            trace_calls(prog, node->data.hw_flag_access.value, reachable_flags);
            break;
        case AST_SILICON_BLOCK:
            for (int i=0; i<node->data.silicon_block.stmt_count; i++)
                trace_calls(prog, node->data.silicon_block.statements[i], reachable_flags);
            break;
        case AST_MICROARCH_CONFIG:
            for (int i=0; i<node->data.microarch_config.config_count; i++)
                trace_calls(prog, node->data.microarch_config.values[i], reachable_flags);
            break;
        case AST_PIPELINE_BLOCK:
            for (int i=0; i<node->data.pipeline_block.stmt_count; i++)
                trace_calls(prog, node->data.pipeline_block.statements[i], reachable_flags);
            break;
        case AST_CACHE_OPERATION:
            trace_calls(prog, node->data.cache_operation.target, reachable_flags);
            break;
        case AST_PREFETCH_OPERATION:
            trace_calls(prog, node->data.prefetch_operation.address, reachable_flags);
            break;
        default:
            break;
    }
}


int codegen_generate(CodeGenerator *gen, ASTNode *ast) {
    AETBGenerator *aetb = aetb_gen_create(gen->output, 2, 1);
    McCtx mc;
    int i;
    if (!gen) return 1;
    if (!(gen->machine_bits == 16 || gen->machine_bits == 32 || gen->machine_bits == 64)) {
        strcpy(gen->error, "Unsupported machine bits");
        return 1;
    }
    if (!gen->target_isa ||
        (strcmp(gen->target_isa, "x86") != 0 &&
         strcmp(gen->target_isa, "x86_64") != 0 &&
         strcmp(gen->target_isa, "aarch64") != 0)) {
        strcpy(gen->error, "Unsupported target ISA for Stage1 codegen");
        return 1;
    }
    if (strcmp(gen->target_isa, "x86_64") == 0 && gen->machine_bits != 64) {
        strcpy(gen->error, "x86_64 requires 64-bit machine mode");
        return 1;
    }
    if (strcmp(gen->target_isa, "aarch64") == 0 && gen->machine_bits != 64) {
        strcpy(gen->error, "aarch64 requires 64-bit machine mode");
        return 1;
    }
    if (!aetb) {
        strcpy(gen->error, "Failed to create AETB generator");
        return 1;
    }
    memset(&mc, 0, sizeof(mc));
    mc.aetb = aetb;
    mc.entry_point = 0;
    mc.machine_bits = gen->machine_bits;
    mc.target_isa = gen->target_isa;
    mc.target_format = gen->target_format;
    mc.runtime = gen->runtime;
    mc.current_func_is_efi = 0;
    
    /* === 新增：初始化无循环环境 === */
    mc.break_label = -1;
    mc.continue_label = -1;
    
    if (!ast || ast->type != AST_PROGRAM) {
        if (aetb_gen_finalize(aetb) != 0) {
            strcpy(gen->error, "Failed to finalize minimal AETB binary");
            aetb_gen_destroy(aetb);
            return 1;
        }
        aetb_gen_destroy(aetb);
        return 0;
    }
    
    if (codegen_collect_externs(gen, ast) != 0) {
        mc_ctx_free(&mc);
        aetb_gen_destroy(aetb);
        return 1;
    }
    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        if (!decl) continue;
        if (decl->type == AST_FUNC_DECL && decl->data.func_decl.is_extern && decl->data.func_decl.name) {
            aetb_gen_add_symbol(aetb, decl->data.func_decl.name, 1, 2, 0, 0, 0);
        }
    }

    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        if (!decl || decl->type != AST_STRUCT_DECL) continue;
        if (mc_add_struct_layout(&mc, decl) != 0) {
            /* CR-1: carry the precise diagnostic (invalid type name / array length)
             * out of mc_type_size_from_name, exactly as the call-resolution and
             * function-emission paths already do (T2.0.3: name the offender). */
            snprintf(gen->error, sizeof(gen->error), "%s%s%s",
                     "Failed to build struct layout table",
                     mc.err[0] ? ": " : "", mc.err[0] ? mc.err : "");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            return 1;
        }
    }

    /* Collect every function's scalar signature before emitting any body: call
     * sites need the return class (float printing, signed comparisons) and the
     * parameter types (implicit int <-> float conversion) even for forward
     * references. */
    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        if (!decl || decl->type != AST_FUNC_DECL) continue;
        if (mc_register_func_sig(&mc, decl) != 0) {
            strcpy(gen->error, "Out of memory collecting function signatures");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            return 1;
        }
    }

        for (i = 0; i < ast->data.program.decl_count; i++) {
            ASTNode *decl = ast->data.program.declarations[i];
            uint64_t const_value = 0;
            ASTNode *const_init = NULL;
        // 核心修复：必须且仅当该声明被显式标记为常量（let / is_const == true）时，才允许注册为编译期常量
        if (!decl || decl->type != AST_VAR_DECL || !decl->data.var_decl.name || !decl->data.var_decl.is_const) continue;
        const_init = decl->data.var_decl.init ? decl->data.var_decl.init : decl->data.var_decl.init_value;
        if (!const_init) continue;
        if (mc_eval_const_expr(&mc, const_init, &const_value) == 0) {
            if (mc_find_symbol(mc.const_symbols, mc.const_symbol_count, decl->data.var_decl.name) == NULL) {
                const char *const_type = (decl->data.var_decl.type &&
                                          decl->data.var_decl.type->type == AST_TYPE)
                                             ? decl->data.var_decl.type->data.type.name : NULL;
                /* An untyped constant whose initializer is floating point must
                 * still be known to be floating: otherwise its IEEE-754 bits
                 * would later be converted as if they were an integer. */
                if (!const_type) {
                    McScalarClass cc = mc_expr_scalar_class(&mc, const_init);
                    if (cc == MC_SC_F64) const_type = "Double";
                    else if (cc == MC_SC_F32) const_type = "Float";
                }
                const_value = mc_const_coerce_bits(const_value,
                                                   mc_expr_scalar_class(&mc, const_init),
                                                   const_type);
                if (mc_add_const_symbol(&mc, decl->data.var_decl.name, const_type,
                                        const_value) != 0) {
                    strcpy(gen->error, "Failed to register constant symbol");
                    mc_ctx_free(&mc);
                    aetb_gen_destroy(aetb);
                    return 1;
                }
            }
        } else if (const_init->type != AST_ARRAY_LITERAL) {
            /* SD-2 (must not be silent): a `const` whose initializer cannot be
             * folded used to be dropped twice over -- the name was never entered
             * in the constant table AND its ConstantTruth cell stayed all-zero, so
             * `const BYTES = FIELDS * 8` read back as 0 while `FIELDS * 8`
             * evaluated to 64 (`.aki` constant/truth cell at file offset 0x8f4 was
             * eight zero bytes).  A constant that is not a constant is an error,
             * not a zero. */
            snprintf(gen->error, sizeof(gen->error),
                     "Constant '%s' initializer is not a compile-time constant "
                     "(line %d); SD-2: constant arithmetic must fold",
                     decl->data.var_decl.name, decl->line);
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            return 1;
        }
    }

    /* Enum ordinals: `\Case` is the documented shorthand in a match arm, so the
     * enum cases become compile-time constants (0, 1, ... unless the declaration
     * gives an explicit ordinal, after which numbering continues from it). */
    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        uint64_t ordinal = 0;
        int k;
        if (!decl || decl->type != AST_ENUM_DECL) continue;
        for (k = 0; k < decl->data.enum_decl.case_count; k++) {
            const char *cname = decl->data.enum_decl.case_names ?
                                    decl->data.enum_decl.case_names[k] : NULL;
            ASTNode *cvalue = decl->data.enum_decl.case_values ?
                                  decl->data.enum_decl.case_values[k] : NULL;
            char ename[512];
            int n;
            if (!cname) continue;
            n = snprintf(ename, sizeof(ename), "\\%s", cname);
            if (n < 0 || (size_t)n >= sizeof(ename)) continue;
            if (cvalue) {
                if (mc_eval_const_expr(&mc, cvalue, &ordinal) != 0) {
                    snprintf(gen->error, sizeof(gen->error),
                             "Enum '%s' case '%s' ordinal is not a compile-time constant "
                             "(line %d)",
                             decl->data.enum_decl.name ? decl->data.enum_decl.name : "?",
                             cname, decl->line);
                    mc_ctx_free(&mc);
                    aetb_gen_destroy(aetb);
                    return 1;
                }
            }
            if (!mc_find_symbol(mc.const_symbols, mc.const_symbol_count, ename)) {
                if (mc_add_const_symbol(&mc, ename, "UInt64", ordinal) != 0) {
                    strcpy(gen->error, "Failed to register enum constant");
                    mc_ctx_free(&mc);
                    aetb_gen_destroy(aetb);
                    return 1;
                }
            }
            ordinal++;
        }
    }

    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        const char *type_name = NULL;
        uint32_t storage_size;
        size_t truth_off;
        uint64_t init_value = 0;
        uint8_t zero = 0;
        if (!decl || decl->type != AST_VAR_DECL || !decl->data.var_decl.name) continue;
        /* E-0.3: ABI prelude constants are compile-time values only (they were
         * registered in the constant table above).  Giving them storage would
         * shift the ConstantTruth layout -- and with it every RIP-relative
         * displacement in ActFlow -- for sources that never use an ABI name, so
         * they are deliberately not materialised. */
        if (decl->data.var_decl.is_abi_prelude) continue;
        if (mc_find_symbol(mc.global_symbols, mc.global_symbol_count, decl->data.var_decl.name)) continue;
        if (decl->data.var_decl.type && decl->data.var_decl.type->type == AST_TYPE) {
            type_name = decl->data.var_decl.type->data.type.name;
        }
        storage_size = mc_local_slot_size(&mc, type_name);
        if (storage_size == 0) {
            /* CR-1: the type text was rejected (invalid/zero array length).  The old
             * `if (storage_size == 0) storage_size = 8;` is exactly how the Keybd ring
             * page silently collapsed from 0x1100 to 0x882. */
            snprintf(gen->error, sizeof(gen->error),
                     "Global '%s' has an invalid type '%s': %s",
                     decl->data.var_decl.name, type_name ? type_name : "<null>",
                     mc.err[0] ? mc.err : "unparseable array length");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            return 1;
        }

        /*
         * 优化：PulseMemory 优化策略
         * 只有当没有显式初始值时，才统一放入 PulseMemory (BSS) 段，避免二进制体积极度膨胀；
         * 若有显式初始值，即使大于 8 字节也必须保存在 ConstantTruth/MirrorState 中，
         * 并通过数组字面量循环将其具体数值顺序填入，避免初值丢失或强制清零。
         */
        int is_pulse_mem = 0;
        if (decl->data.var_decl.init == NULL) {
            is_pulse_mem = 1;
        }

        if (is_pulse_mem) {
            truth_off = mc.pulse_memory_size;
            mc.pulse_memory_size += storage_size;
            if (mc_add_global_symbol(&mc, decl->data.var_decl.name, type_name, (uint64_t)truth_off) != 0) {
                strcpy(gen->error, "Failed to register global symbol");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                return 1;
            }
            /* 将符号的 kind 修正为 MC_SYM_PULSE_MEM */
            McSymbol *added_sym = mc_find_symbol(mc.global_symbols, mc.global_symbol_count, decl->data.var_decl.name);
            if (added_sym) {
                added_sym->kind = 6; /* MC_SYM_PULSE_MEM = 6 */
            }
        } else {
            truth_off = mc.truth.size;
            if (mc_reserve(&mc.truth, storage_size) != 0) {
                strcpy(gen->error, "Failed to allocate global storage");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                return 1;
            }
            memset(mc.truth.data + mc.truth.size, 0, storage_size);
            if (decl->data.var_decl.init) {
                if (decl->data.var_decl.init->type == AST_ARRAY_LITERAL) {
                    ASTNode *arr = decl->data.var_decl.init;
                    /*
                     * 元素宽度修复（R-31，2025 轮次 7）。
                     *
                     * 原实现无条件把每个元素当作 **1 字节** 写出：
                     *     data[base + k] = (uint8_t)value;
                     * 于是任何元素宽度 > 1 的常量数组都只把**前 N 个元素的最低字节**
                     * 依次写进数组头部，其余全为 0 —— 编译通过、运行期静默读到错数据，
                     * 属 R-16"静默错误代码生成"的最坏一类。
                     *
                     * 真实事故：`const IY/VEC/NAMES: [32]UInt64`（异常向量名）读出来是
                     *     23 23 4E 23 23 23 23 23  ==  "##N#####"
                     * 即 8 个元素的低字节；向量名因此整列为空或乱码。
                     * `UInt8` 常量数组（HAS/ERROR、IST、SEVERITY）恰好正确，所以
                     * 这个缺陷长期只表现为"某一个表神秘为空"。
                     *
                     * 现在按**声明类型推导的元素宽度**与 stride 写入，小端逐元素 memcpy：
                     *   * 元素宽度取自 `[N]T` 的 T（复用既有 helper，带 1 字节回退）；
                     *   * 边界以 `off + elem_size <= storage_size` 判定，越界即停；
                     *   * 非字面量元素（表达式）跳过，沿用既有行为。
                     * 对 `UInt8` 数组，elem_size == 1，生成结果与修复前逐字节一致。
                     */
                    uint32_t elem_size = mc_array_elem_size_from_type_name(&mc, type_name, 1);
                    int k;
                    if (elem_size == 0 || elem_size > storage_size) elem_size = 1;
                    for (k = 0; k < arr->data.array_literal.element_count; k++) {
                        ASTNode *elem = arr->data.array_literal.elements[k];
                        size_t off;
                        uint64_t elem_value;
                        if (!elem || elem->type != AST_LITERAL) continue;
                        off = (size_t)k * (size_t)elem_size;
                        if (off + (size_t)elem_size > (size_t)storage_size) break;
                        elem_value = (uint64_t)elem->data.literal.value.int_value;
                        memcpy(mc.truth.data + mc.truth.size + off, &elem_value, elem_size);
                    }
                } else if (mc_eval_const_expr(&mc, decl->data.var_decl.init, &init_value) == 0 &&
                           storage_size <= 8) {
                    init_value = mc_const_coerce_bits(init_value,
                                                      mc_expr_scalar_class(&mc, decl->data.var_decl.init),
                                                      type_name);
                    memcpy(mc.truth.data + mc.truth.size, &init_value, storage_size);
                } else if (decl->data.var_decl.init->type != AST_ARRAY_LITERAL &&
                           mc_eval_const_expr(&mc, decl->data.var_decl.init, &init_value) != 0) {
                    /* SD-2 (must not be silent): a top-level initializer the
                     * compiler cannot evaluate used to leave the cell zero-filled.
                     * The value is either emitted or the build fails -- it is never
                     * silently replaced by 0.  (Measured before the change: the
                     * AethelOS tree and the compiler corpus contain no such
                     * declaration, so this is a gate, not a behaviour change.) */
                    snprintf(gen->error, sizeof(gen->error),
                             "Global '%s' initializer is not a compile-time constant "
                             "(line %d); SD-2: the cell would otherwise be emitted as 0",
                             decl->data.var_decl.name, decl->line);
                    mc_ctx_free(&mc);
                    aetb_gen_destroy(aetb);
                    return 1;
                }
            } else if (storage_size == 0) {
                memcpy(mc.truth.data + mc.truth.size, &zero, 1);
            }
            mc.truth.size += storage_size;
            if (mc_add_global_symbol(&mc, decl->data.var_decl.name, type_name, (uint64_t)truth_off) != 0) {
                strcpy(gen->error, "Failed to register global symbol");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                return 1;
            }
        }
    }

    int found_entry = 0;
    int entry_idx = -1;
    if (gen->target_format == FORMAT_ROM &&
        (gen->entry_point_name == NULL || strlen(gen->entry_point_name) == 0)) {
        gen->entry_point_name = "rom/entry";
    }
    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        if (!decl || decl->type != AST_FUNC_DECL) continue;
        
        if (has_entry_decorator(decl)) {
            found_entry = 1;
            entry_idx = i;
            if (gen->entry_point_name == NULL || strlen(gen->entry_point_name) == 0) {
                gen->entry_point_name = decl->data.func_decl.name;
            }
            break;
        } else if (gen->entry_point_name && decl->data.func_decl.name && strcmp(gen->entry_point_name, decl->data.func_decl.name) == 0) {
            found_entry = 1;
            entry_idx = i;
        }
    }
    /* E-0.4: record the *fact* that this unit declared an entry, independently of
     * whether its offset happens to be 0 (which is a legal ActFlow offset). */
    gen->has_explicit_entry = found_entry;

    /* 执行死代码消除 (DCE) 分析 */
    int *reachable_flags = (int *)calloc(ast->data.program.decl_count, sizeof(int));
    if (!reachable_flags) {
        strcpy(gen->error, "Out of memory for reachability analysis");
        mc_ctx_free(&mc);
        aetb_gen_destroy(aetb);
        return 1;
    }

    if (gen->target_format == FORMAT_EXE && !found_entry) {
        strcpy(gen->error, "EXE target requires an explicit @entry function or --entry");
        mc_ctx_free(&mc);
        aetb_gen_destroy(aetb);
        return 1;
    }
    
    if (gen->target_format == FORMAT_EXE && !found_entry) {
        strcpy(gen->error, "EXE target requires an explicit @entry function or --entry");
        mc_ctx_free(&mc);
        aetb_gen_destroy(aetb);
        free(reachable_flags);
        return 1;
    }

    if (gen->target_format == FORMAT_EXE || gen->target_format == MC_TF_MACOS) {
        /* EXE / macOS：启用严格的死代码消除 (DCE) 以精简应用体积 */
        if (found_entry && entry_idx >= 0) {
            reachable_flags[entry_idx] = 1;
            trace_calls(ast, ast->data.program.declarations[entry_idx]->data.func_decl.body, reachable_flags);
        }
        
        /* 保留所有硬件门函数 (@gate) 防止被误删 */
        for (i = 0; i < ast->data.program.decl_count; i++) {
            ASTNode *decl = ast->data.program.declarations[i];
            if (decl && decl->type == AST_FUNC_DECL && get_gate_type(decl) != NULL) {
                if (!reachable_flags[i]) {
                    reachable_flags[i] = 1;
                    trace_calls(ast, decl->data.func_decl.body, reachable_flags);
                }
            }
        }
    } else {
        /* 核心修复：内核镜像 (AKI) 或 ROM 格式
         * 内嵌的 AE 编译器、PMM、VMM、IPC 调度器等是以共享模块形态存在，
         * 不一定由 entry 直接静态调用，绝不能做全局 DCE。
         * 强制保留所有符号，拒绝裁剪！ */
        for (i = 0; i < ast->data.program.decl_count; i++) {
            reachable_flags[i] = 1;
        }
    }

    if (gen->target_format == FORMAT_EXE) {
        if (!mc_is_x64(&mc)) {
            strcpy(gen->error, "EXE target currently requires x86_64 code generation");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            free(reachable_flags);
            return 1;
        }
        if (mc_emit_exe_portal_entry(&mc, gen->entry_point_name) != 0) {
            strcpy(gen->error, "Failed to emit EXE portal bootstrap entry");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            free(reachable_flags);
            return 1;
        }
    }

    /* 发射前预注册全部函数名（偏移置为 PENDING 哨兵）。
     * 这样函数体内的 &later_func / later_func 取地址能够识别为“已知但尚未发射”，
     * 生成 lea reg,[rip+0] 并登记前向引用修正，而不是退化成常量 0。 */
    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        if (!decl || decl->type != AST_FUNC_DECL) continue;
        if (decl->data.func_decl.is_extern) continue;
        if (!decl->data.func_decl.name) continue;
        if (!reachable_flags[i]) continue;
        if (mc_ctx_add_func(&mc, decl->data.func_decl.name,
                            MC_FUNC_OFFSET_PENDING, 0) != 0) {
            strcpy(gen->error, "Failed to pre-register function symbol");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            free(reachable_flags);
            return 1;
        }
    }

    for (i = 0; i < ast->data.program.decl_count; i++) {
        ASTNode *decl = ast->data.program.declarations[i];
        if (!decl) continue;
        if (decl->type == AST_FUNC_DECL) {
            /* 关键逻辑：跳过未被入口点调用的外部函数（死代码消除） */
            if (!reachable_flags[i]) {
                continue;
            }

            if (mc_emit_function(&mc, decl) != 0) {
                /* Prefer the precise diagnostic recorded by mc_error() (symbol name
                 * + source line). The generic message is the fallback for failures
                 * that have no better explanation. (T2.0.3) */
                if (mc.err[0]) {
                    snprintf(gen->error, sizeof(gen->error),
                             "Failed to emit function machine code: %s: %s",
                             decl->data.func_decl.name ? decl->data.func_decl.name : "<anonymous>",
                             mc.err);
                } else {
                    snprintf(gen->error, sizeof(gen->error),
                             "Failed to emit function machine code: %s (line %d)",
                             decl->data.func_decl.name ? decl->data.func_decl.name : "<anonymous>",
                             decl->line);
                }
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                free(reachable_flags);
                return 1;
            }
            
            if (decl->data.func_decl.name) {
                if (gen->target_format == FORMAT_EXE) {
                    /* EXE target uses the dedicated portal bootstrap as the PE
                     * entry point. User functions remain normal call targets. */
                } else if (has_entry_decorator(decl)) {
                    size_t j;
                    for (j = 0; j < mc.func_count; j++) {
                        if (strcmp(mc.funcs[j].name, decl->data.func_decl.name) == 0) {
                            mc.entry_point = mc.funcs[j].offset;
                            break;
                        }
                    }
                } else if (gen->entry_point_name && strcmp(gen->entry_point_name, decl->data.func_decl.name) == 0) {
                    size_t j;
                    for (j = 0; j < mc.func_count; j++) {
                        if (strcmp(mc.funcs[j].name, decl->data.func_decl.name) == 0) {
                            mc.entry_point = mc.funcs[j].offset;
                            break;
                        }
                    }
                }
            }
        } else if (decl->type == AST_VAR_DECL) {
            const char *var_name = decl->data.var_decl.name;
            /* E-0.3: ABI prelude constants live only in the compile-time constant
             * table (see the ConstantTruth loop above).  They must not land in
             * MirrorState as "default mutable globals with an 8-byte zero
             * placeholder" -- that would both fabricate storage the ABI never asked
             * for and push ~254 spurious entries into the AETB symbol table. */
            if (decl->data.var_decl.is_abi_prelude) continue;
            if (var_name) {
                McSymbol *gsym = mc_find_symbol(mc.global_symbols, mc.global_symbol_count, var_name);
                if (gsym) {
                    /* 已由前置逻辑注册：如果是 MC_SYM_GLOBAL(5) 则属于 ConstantTruth，如果是 6 则属于 PulseMemory */
                    uint16_t section_idx = 3; /* Section 3: ConstantTruth */
                    uint64_t val = gsym->const_value;
                    if (gsym->kind == 6) {
                        section_idx = 4; /* Section 4: PulseMemory (BSS) */
                    }
                    aetb_gen_add_symbol(aetb, var_name, 0, 1, section_idx, val, mc_type_size_from_name(&mc, gsym->type_name));
                } else {
                    /* 默认的可变全局变量，保留在 MirrorState (Section 2) 中，并写入 8 字节零占位 */
                    uint8_t zero8[8] = {0};
                    uint64_t var_off = aetb->mirror_state_size;
                    aetb_gen_emit_mirror_state(aetb, zero8, sizeof(zero8));
                    aetb_gen_add_symbol(aetb, var_name, 0, 1, 2, var_off, sizeof(zero8));
                }
            }
        }
    }

    /* Export compiler facts directly (never via AETB).  AECB's [Symbols],
     * [Strings] and [Imports] blocks consume these arrays. */
    if (gen->runtime) {
        CodegenRuntime *rt = gen->runtime;
        size_t si;
        for (si = 0; si < mc.func_count; si++) {
            if (mc.funcs[si].name)
                codegen_runtime_add_symbol(rt, mc.funcs[si].name,
                                           mc.funcs[si].offset, mc.funcs[si].size,
                                           CODEGEN_SYMBOL_FUNCTION, 1);
        }
        for (si = 0; si < mc.global_symbol_count; si++) {
            McSymbol *gs = &mc.global_symbols[si];
            uint64_t sz;
            uint32_t section;
            if (!gs->name || gs->kind < MC_SYM_GLOBAL) continue;
            section = (gs->kind == MC_SYM_PULSE_MEM) ? 4u : 3u;
            sz = mc_type_size_from_name(&mc, gs->type_name);
            if (sz == 0) sz = 8;
            codegen_runtime_add_symbol(rt, gs->name, gs->const_value, sz,
                                       CODEGEN_SYMBOL_DATA, section);
        }
        for (si = 0; si < rt->extern_count; si++)
            codegen_runtime_add_import(rt, rt->externs[si].symbol, rt->externs[si].dylib);
    }

    if (gen->target_format == MC_TF_MACOS || gen->target_format == MC_TF_AECB) {
        const AetheliumAbiProfile *abi = gen->abi_profile;
        CodegenRuntime *rt = gen->runtime;
        size_t stub_off;
        if (!rt || !abi) {
            strcpy(gen->error, "hosted target requires an [ABI] profile");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            free(reachable_flags);
            return 1;
        }
        if (!found_entry) {
            strcpy(gen->error, "hosted target requires an explicit @entry function or --entry");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            free(reachable_flags);
            return 1;
        }
        if (!mc_is_aarch64(&mc)) {
            strcpy(gen->error, "hosted target currently supports AArch64 only");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            free(reachable_flags);
            return 1;
        }
        if (abi->entry_kind != AETHEL_ABI_RUNTIME_CALL) {
            strcpy(gen->error, "hosted ABI profile must declare Runtime/Entry as call");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            free(reachable_flags);
            return 1;
        }
        rt->user_entry_offset = mc.entry_point;
        stub_off = mc.code.size;
        /* bl <user @entry> -- x0 carries the entry return value into exit(). */
        if (mc_emit_a64_insn(&mc.code, a64_insn_bl(0)) != 0 ||
            mc_patch_a64_b26(&mc.code, stub_off, (int64_t)mc.entry_point) != 0) {
            strcpy(gen->error, "Failed to emit runtime entry stub (entry out of BL range)");
            mc_ctx_free(&mc);
            aetb_gen_destroy(aetb);
            free(reachable_flags);
            return 1;
        }
        if (abi->exit.kind == AETHEL_ABI_RUNTIME_CALL) {
            if (gen->target_format == MC_TF_AECB) {
                strcpy(gen->error, "aecb: external-call exit ABI needs import tables "
                                   "(not implemented); use a syscall ABI for ELF");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                free(reachable_flags);
                return 1;
            }
            if (!abi->exit.symbol[0] ||
                mc_emit_external_call(&mc, abi->exit.symbol, abi->exit.dylib) != 0) {
                strcpy(gen->error, "Failed to emit runtime exit call");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                free(reachable_flags);
                return 1;
            }
        } else if (abi->exit.kind == AETHEL_ABI_RUNTIME_SYSCALL) {
            int nreg = mc_a64_reg_id_from_name(abi->syscall_number_reg);
            if (nreg < 0) nreg = 8;
            if (mc_emit_a64_load_imm_reg(&mc, nreg, abi->exit.number) != 0 ||
                mc_emit_a64_insn(&mc.code, A64_INSN_SVC_0) != 0) {
                strcpy(gen->error, "Failed to emit runtime exit syscall");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                free(reachable_flags);
                return 1;
            }
        } else {
            if (mc_emit_a64_insn(&mc.code, A64_INSN_RET) != 0) {
                strcpy(gen->error, "Failed to emit runtime entry return");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                free(reachable_flags);
                return 1;
            }
        }
        rt->runtime_entry_offset = stub_off;
        rt->has_runtime_entry = 1;
    }

    if (mc_resolve_calls(&mc) != 0) {
        snprintf(gen->error, sizeof(gen->error), "%s%s",
                 "Failed to resolve/relocate call sites",
                 mc.err[0] ? mc.err : "");
        mc_ctx_free(&mc);
        aetb_gen_destroy(aetb);
        free(reachable_flags);
        return 1;
    }

    /* 全部函数发射完毕：回填 &func / func 形式的前向引用位移 */
    if (mc_resolve_func_addr_fixups(&mc) != 0) {
        snprintf(gen->error, sizeof(gen->error), "%s: %s",
                 "Failed to resolve forward function address references",
                 mc.err[0] ? mc.err : "<unknown symbol>");
        mc_ctx_free(&mc);
        aetb_gen_destroy(aetb);
        free(reachable_flags);
        return 1;
    }

    if (mc.code.size > UINT32_MAX) {
        strcpy(gen->error, "Generated code section too large");
        mc_ctx_free(&mc);
        aetb_gen_destroy(aetb);
        free(reachable_flags);
        return 1;
    }

    uint32_t mirror_state_size = aetb->mirror_state_size;

    if ((gen->target_format == MC_TF_MACOS || gen->target_format == MC_TF_AECB) && gen->runtime) {
        CodegenRuntime *rt = gen->runtime;
        size_t zi;
        rt->code_size = mc.code.size;
        rt->mirror_size = mirror_state_size;
        rt->truth_size = mc.truth.size;
        rt->pulse_size = mc.pulse_memory_size;
        if (!rt->has_runtime_entry) rt->runtime_entry_offset = 0;
        if (rt->user_entry_offset == 0) rt->user_entry_offset = mc.entry_point;
        for (zi = 0; zi < mc.truth_fixup_count; zi++) {
            uint64_t target = mc.truth_fixups[zi].truth_off;
            int is_pulse = (target >> 63) & 1u;
            target &= ~(1ULL << 63);
            if (codegen_runtime_add_zone_fixup(rt, mc.truth_fixups[zi].code_off,
                                               target, is_pulse) != 0) {
                strcpy(gen->error, "Out of memory recording zone relocation");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                free(reachable_flags);
                return 1;
            }
            rt->zone_fixups[rt->zone_fixup_count - 1].form =
                mc.truth_fixups[zi].form;
        }
    }

    uint64_t cr2_pulse_base_file = 0;   /* CR-2b: computed below, before the fixups */

    /* =====================================================================
     * CR-2b: the zero tail's base, as the EMITTER will write it.
     *
     * The emitters (CR-2) append an explicit zero pad after their last zone and
     * write `pulse/memory offset` (0xF0) = the PADDED file length.  Every
     * RIP-relative reference to a zero-tail global must be resolved against that
     * padded length: `ModuleLoader.ae::ml/vitalize` maps the region at
     * `window base + pulse/off`, so a reference resolved against the unpadded
     * content end is short by exactly the pad.
     *
     * Measured on `Keybd.hda`: the ring page was addressed at file 0x1ABA while
     * pulse/off was 0x2000, so the runtime ring VA was `0x100201ABA` (`& 7 == 2`)
     * and `Hdw/PlsB` refused it with `Err/Args r=4`; the keyboard never armed and
     * Acli.aeb was rejected with `why=0x40`.
     *
     * The content end depends on the container, because the pad starts after the
     * LAST zone its writer emits:
     *   .aetb/.aeb  header + act/flow + mirror + truth + reloc + symtab + strtab
     *   .hda/.srv   header + act/flow + mirror + truth          (no tables)
     *   .aki        the weaver's nexus layout (its own branch below)
     * Everything else (flat .bin/.let/.rom/...) keeps the historical content-end
     * base -- those writers append no pad, so there is nothing to align to.
     *
     * The function symbols must be counted here, which is why their emission moved
     * above this block: they are what sizes the symtab and the strtab.
     * ===================================================================== */
    /* Debug-only sidecar map (AETHEL_EMIT_MAP=<path>): function symbol ->
     * code offset/size for the emitted image. The AKI container has no
     * strtab, so without this a crash RIP can only be matched by guessing
     * function prologues; this is a tooling aid, never part of the artifact. */
    {
        const char *map_path = getenv("AETHEL_EMIT_MAP");
        if (map_path && map_path[0]) {
            FILE *mf = fopen(map_path, "w");
            if (mf) {
                int mi;
                fprintf(mf, "# funcs=%d entry_candidate=%llu\n",
                        (int)mc.func_count,
                        (unsigned long long)mc.entry_point);
                for (mi = 0; mi < (int)mc.func_count; mi++) {
                    fprintf(mf, "%016llx %llu %s\n",
                            (unsigned long long)mc.funcs[mi].offset,
                            (unsigned long long)mc.funcs[mi].size,
                            mc.funcs[mi].name ? mc.funcs[mi].name : "?");
                }
                fclose(mf);
            }
        }
    }
    for (i = 0; i < (int)mc.func_count; i++) {
        aetb_gen_add_symbol(aetb,
                            mc.funcs[i].name,
                            1,
                            1,
                            1,
                            mc.funcs[i].offset,
                            mc.funcs[i].size);
    }

    {
        int cr2_tf = gen->target_format;
        int cr2_pads = (cr2_tf == MC_TF_AETB || cr2_tf == MC_TF_AEB ||
                        cr2_tf == MC_TF_AKI || cr2_tf == MC_TF_SRV ||
                        cr2_tf == MC_TF_HDA);
        uint64_t cr2_zone_end = (uint64_t)AETHEL_HEADER_SIZE + (uint64_t)mc.code.size +
                                (uint64_t)mirror_state_size + (uint64_t)mc.truth.size;
        if (cr2_tf == MC_TF_AETB || cr2_tf == MC_TF_AEB) {
            cr2_zone_end += (uint64_t)aetb->reloc_count * 16u +
                            (uint64_t)aetb->symbol_count * 32u +
                            (uint64_t)aetb->strtab_size;
        }
        cr2_pulse_base_file = cr2_pads
            ? ((cr2_zone_end + ((uint64_t)AETB_PULSE_ALIGN - 1)) &
               ~((uint64_t)AETB_PULSE_ALIGN - 1))
            : cr2_zone_end;
    }

    for (i = 0; i < (int)mc.truth_fixup_count; i++) {
        size_t code_off = mc.truth_fixups[i].code_off;
        size_t truth_off = mc.truth_fixups[i].truth_off;
        int64_t target_off;
        int is_pulse = 0; /* 声明局部标志位，解决 undeclared 错误 */

        if (truth_off & (1ULL << 63)) {
            is_pulse = 1;
            truth_off &= ~(1ULL << 63);
        }

        if (gen->target_format == 1) { /* FORMAT_AKI */
            /* 严格声明与打包器完全一致的 Manifest 文本常量，禁止阉割，确保大小物理自适应 */
            const char source_manifest[] = "Oligarchs lock bootloaders to make users tenants; we reclaim absolute sovereignty.\n";
            const char sip_manifest[] = "We reject the POSIX abstraction theater, its 1970s byte-stream heresy.\n";
            const char morph_manifest[] = "Code is not pork on the fork-exec butcher's block; A-Instances are instantiated in a resonance sphere\n";
            
            uint64_t source_size = sizeof(source_manifest) - 1;
            uint64_t sip_size = sizeof(sip_manifest) - 1;
            uint64_t morph_size = sizeof(morph_manifest) - 1;
            
            /* 显式保留头部偏移，用物理公式替代生硬的硬编码常数 */
            uint64_t user_payload_offset = 236 + source_size + sip_size + morph_size;
            
            uint64_t expanded_code_size = (mc.code.size < 1024) ? 1024 : mc.code.size;
            uint64_t truth_static_offset = (256 + expanded_code_size + 15) & ~15ULL;
            uint64_t truth_used_size = 356 + mirror_state_size;
            uint64_t expanded_mirror_size = (truth_used_size < 512) ? 512 : truth_used_size;
            uint64_t aethela_logic_offset = (truth_static_offset + expanded_mirror_size + 15) & ~15ULL;
            
            /* mc.truth.size 严禁在计算前提前对齐，必须使用其原始物理尺寸参与 Zone 边界排布计算 */
            uint64_t aethela_used_size = 236 + source_size + sip_size + morph_size + mc.truth.size;
            uint64_t expanded_constant_size = (aethela_used_size < 2048) ? 2048 : aethela_used_size;
            
            if (is_pulse) {
                uint64_t nexus_offset = (aethela_logic_offset + expanded_constant_size + 15) & ~15ULL;
                uint64_t nexus_size = 16 + 8 * 72; /* sizeof(AKINexusHeader) + 8 * sizeof(AKINexusEntry) = 592 */
                /* CR-2b: the AKI weaver pads the artifact to AETB_PULSE_ALIGN before
                 * it writes `pulse/off` (0xF0), so the base every zero-tail global is
                 * addressed against is the PAGE-aligned length, not the 16-aligned
                 * content end.  Resolving here against the unpadded end left each
                 * reference `pad` bytes short of the region the header declares. */
                uint64_t pulse_memory_offset =
                    (nexus_offset + nexus_size + ((uint64_t)AETB_PULSE_ALIGN - 1)) &
                    ~((uint64_t)AETB_PULSE_ALIGN - 1);

                target_off = (int64_t)pulse_memory_offset - 256 + (int64_t)truth_off;
            } else {
                /* 显式利用物理头部偏移计算 target_off，拒绝隐藏逻辑 */
                target_off = (int64_t)aethela_logic_offset - 256 + (int64_t)user_payload_offset + (int64_t)truth_off;
            }
        } else if (gen->target_format == FORMAT_EXE || gen->target_format == FORMAT_PE || gen->target_format == FORMAT_WSYS || gen->target_format == 4 || gen->target_format == 7) {
            /* EXE/PE/WSYS format aligns sections to SectionAlignment (usually 0x1000) */
            uint64_t code_aligned = (mc.code.size + 0xFFF) & ~0xFFF;
            uint64_t mirror_aligned = (mirror_state_size > 0) ? ((mirror_state_size + 0xFFF) & ~0xFFF) : 0;
            if (is_pulse) {
                uint64_t truth_aligned = (mc.truth.size > 0) ? ((mc.truth.size + 0xFFF) & ~0xFFF) : 0;
                target_off = (int64_t)code_aligned + (int64_t)mirror_aligned + (int64_t)truth_aligned + (int64_t)truth_off;
            } else {
                target_off = (int64_t)code_aligned + (int64_t)mirror_aligned + (int64_t)truth_off;
            }
        } else {
            /* The code buffer starts 256 bytes into the file for every format that
             * reaches this branch (`.aetb`/`.aeb`, `.hda`, `.srv`), so a buffer
             * offset is a file offset minus AETHEL_HEADER_SIZE. */
            uint64_t truth_base = (uint64_t)mc.code.size + (uint64_t)mirror_state_size;
            if (is_pulse) {
                /* CR-2b: the zero tail's base is the artifact's FILE LENGTH, and the
                 * emitter (CR-2) pads the file to AETB_PULSE_ALIGN.  The base a
                 * zero-tail global is addressed against is therefore the PADDED
                 * length, not the content end.
                 *
                 * Measured before this fix on `Keybd.hda`: the code addressed the
                 * ring page at file 0x1ABA while `pulse/off` (the declared base, and
                 * the offset ModuleLoader maps the zero tail at) was 0x2000 -- a
                 * 0x546-byte stale skew.  Runtime ring VA = 0x1002000000 + 0x1ABA,
                 * `& 7 == 2`, so `Hdw/PlsB` refused it with `Err/Args r=4`, the
                 * keyboard never armed and Acli.aeb was rejected with `why=0x40`.
                 * Every one of these references was short by exactly the pad. */
                target_off = (int64_t)cr2_pulse_base_file - (int64_t)AETHEL_HEADER_SIZE +
                             (int64_t)truth_off;
            } else {
                target_off = (int64_t)truth_base + (int64_t)truth_off;
            }
        }

        if (mc_is_aarch64(&mc)) {
            int64_t target = target_off;
            int64_t pc = (int64_t)code_off;
            if (mc.truth_fixups[i].form == 1u) {
                int64_t page_disp = (target & ~0xFFFLL) - (pc & ~0xFFFLL);
                if (mc_patch_a64_adrp_add(&mc.code, code_off, page_disp,
                                          (uint32_t)(target & 0xFFFu)) != 0) {
                    strcpy(gen->error, "ADRP+ADD offset to ConstantTruth out of range");
                    mc_ctx_free(&mc);
                    aetb_gen_destroy(aetb);
                    free(reachable_flags);
                    return 1;
                }
            } else {
                int32_t adr_disp = (int32_t)(target - pc);
                if (mc_patch_a64_adr(&mc.code, code_off, adr_disp) != 0) {
                    strcpy(gen->error, "ADR-relative offset to ConstantTruth out of range");
                    mc_ctx_free(&mc);
                    aetb_gen_destroy(aetb);
                    free(reachable_flags);
                    return 1;
                }
            }
        } else {
            int64_t disp64 = target_off - ((int64_t)code_off + 4);
            if (disp64 < INT32_MIN || disp64 > INT32_MAX) {
                strcpy(gen->error, "RIP-relative offset to ConstantTruth out of 32-bit range");
                mc_ctx_free(&mc);
                aetb_gen_destroy(aetb);
                free(reachable_flags);
                return 1;
            }
            mc_patch_rel32(&mc.code, code_off, (int32_t)disp64);
        }
    }

    aetb_gen_emit_act_flow(aetb, mc.code.data, (uint32_t)mc.code.size);
    if (mc.truth.size > 0) {
        aetb_gen_emit_constant_truth(aetb, mc.truth.data, (uint32_t)mc.truth.size);
    }

    if (mc.entry_point == 0 && gen->target_format != FORMAT_EXE) {
        for (i = 0; i < (int)mc.func_count; i++) {
            if (mc.funcs[i].name && strcmp(mc.funcs[i].name, "rom/entry") == 0) {
                mc.entry_point = mc.funcs[i].offset;
                break;
            }
        }
    }

    /* =====================================================================
     * CR-12: the `.aki` entry is POSITIONAL -- and only `.aki`'s is.
     *
     * `AethelOS/Genernal/src/boot/uefi/Stage1.ae:2071` builds the module table
     * entry as
     *     entry = buf + M/Ld64(buf + AKI/OFF/ACT/OFFSET)
     * i.e. the FIRST BYTE of the ActFlow zone, and jumps there.  The `.aki`
     * header does carry `genesis/pt@0x30`, but nothing in the boot chain reads it
     * (the weaver even fills it with the `0x100000` placeholder when the input
     * genesis is 0), so "the first emitted function IS the entry" is real
     * semantics, not a convention.
     *
     * Measured failure this closes: two helper functions were added before
     * `@entry kernel/main` in `KernelMain.ae`.  aethelc emits functions in source
     * order, so ActFlow began with a helper prologue; the machine took
     * `IY/EXC vec=0x6 #UD` immediately, printed no `Kernel.aki active` line, and
     * the whole build had rc=0 with no warning.
     *
     * The other containers are NOT positional: `ModuleLoader.ae` reads an explicit
     * field and adds it to the ActFlow zone offset --
     *     .aeb/.iya  act/flow@0x40 + genesis@0x30
     *     .srv       act/flow@0x40 + genesis@0x30
     *     .hda       act/flow@0x60 + contract/pt@0x30   (0 => explicit refusal)
     * -- and the compiler writes the real `@entry` offset into all of them
     * (measured: entry in the middle of the file -> field = 0x2C, matching the
     * AethelBinary symbol table's `cr12/Main addr=0x2c`).  So this check is
     * deliberately `.aki`-only; for the other four the explicit field is the
     * contract and `tests/e0_assert.py --only entry-explicit` locks it.
     * ===================================================================== */
    if (gen->target_format == MC_TF_AKI && mc.entry_point != 0 &&
        mc.func_count > 0 && mc.entry_point != (uint64_t)mc.funcs[0].offset) {
        const char *entry_name = NULL;
        const char *first_name = mc.funcs[0].name ? mc.funcs[0].name : "<anonymous>";
        for (i = 0; i < (int)mc.func_count; i++) {
            if ((uint64_t)mc.funcs[i].offset == mc.entry_point) {
                entry_name = mc.funcs[i].name;
                break;
            }
        }
        snprintf(gen->error, sizeof(gen->error),
                 "the `.aki` entry is the FIRST emitted function (CR-12): the boot loader "
                 "enters at act/flow@0x40, i.e. offset 0 of the ActFlow zone "
                 "(Stage1.ae:2071), so '@entry %s' at +0x%llx is unreachable while "
                 "'%s' is emitted first at +0x0.  Move the `@entry` function to the top of "
                 "its unit, or move '%s' after it (aethelc emits functions in source order)",
                 entry_name ? entry_name : "<entry>",
                 (unsigned long long)mc.entry_point, first_name, first_name);
        mc_ctx_free(&mc);
        aetb_gen_destroy(aetb);
        free(reachable_flags);
        return 1;
    }

    aetb_gen_set_entry_point(aetb, mc.entry_point);
    /* 新增：将本层编译产生的 PulseMemory 大小写回 CodeGenerator 外部通道 */
    gen->pulse_memory_size = mc.pulse_memory_size;
    /* D-79：`.aetb`/`.aeb` 也要**声明**零尾段（大小与起点）。此前 AETB 的
     * mirror/state 恒为 0，无初值全局的地址落在文件末尾之后却没有任何声明，
     * 装载器只能靠猜（实际用的是 64 KiB 兜底，于是 BSS 带着固件机器码开局）。
     * 唯一来源就是这里的 pulse_memory_size，与 `.aki`/`.hda` 同源。 */
    aetb_gen_set_pulse_memory_size(aetb, mc.pulse_memory_size);
    mc_ctx_free(&mc);
    
    if (aetb_gen_finalize(aetb) != 0) {
        strcpy(gen->error, "Failed to finalize AETB binary");
        aetb_gen_destroy(aetb);
        free(reachable_flags);
        return 1;
    }
    
    free(reachable_flags);
    aetb_gen_destroy(aetb);
    return 0;
}

const char* codegen_get_error(CodeGenerator *gen) {
    return gen->error;
}

/* =========================================================================
 * Hosted weaver contract
 *
 * These are deliberately the only entry points a target-format weaver needs
 * from codegen.  They expose byte offsets and final-address relocation, not
 * codegen internals.
 * ========================================================================= */

int codegen_relocate_zones(CodeGenerator *gen, uint8_t *code, size_t code_size,
                           uint64_t code_va, uint64_t truth_va,
                           uint64_t pulse_va) {
    CodegenRuntime *rt;
    size_t i;
    int a64;
    McBuf view;
    if (!gen || !gen->runtime || !code) {
        if (gen) snprintf(gen->error, sizeof(gen->error), "zone relocation: null generator/buffer");
        return -1;
    }
    rt = gen->runtime;
    a64 = (gen->machine_bits == 64 && gen->target_isa &&
           strcmp(gen->target_isa, "aarch64") == 0);
    view.data = code;
    view.size = code_size;
    view.cap = code_size;
    for (i = 0; i < rt->zone_fixup_count; i++) {
        const McZoneFixup *f = &rt->zone_fixups[i];
        uint64_t base_va = f->is_pulse ? pulse_va : truth_va;
        uint64_t target_va;
        if (base_va == 0) {
            snprintf(gen->error, sizeof(gen->error),
                     "zone relocation: %s zone address is absent",
                     f->is_pulse ? "pulse/memory" : "constant/truth");
            return -1;
        }
        if (f->code_off + 8 > code_size && a64) {
            snprintf(gen->error, sizeof(gen->error),
                     "zone relocation: fixup at 0x%llx is outside ActFlow (0x%zx bytes)",
                     (unsigned long long)f->code_off, code_size);
            return -1;
        }
        if (!a64 && f->code_off + 4 > code_size) {
            snprintf(gen->error, sizeof(gen->error),
                     "zone relocation: fixup at 0x%llx is outside ActFlow (0x%zx bytes)",
                     (unsigned long long)f->code_off, code_size);
            return -1;
        }
        target_va = base_va + f->target_off;
        if (a64) {
            uint64_t insn_va = code_va + f->code_off;
            if (f->form == 1u) {
                int64_t page_disp = (int64_t)(target_va & ~0xFFFULL) -
                                    (int64_t)(insn_va & ~0xFFFULL);
                if (mc_patch_a64_adrp_add(&view, (size_t)f->code_off, page_disp,
                                          (uint32_t)(target_va & 0xFFFu)) != 0) {
                    snprintf(gen->error, sizeof(gen->error),
                             "zone relocation: ADRP+ADD range error (code=0x%llx target=0x%llx)",
                             (unsigned long long)insn_va, (unsigned long long)target_va);
                    return -1;
                }
            } else {
                int64_t disp = (int64_t)target_va - (int64_t)insn_va;
                if (disp < -(1LL << 20) || disp >= (1LL << 20) ||
                    mc_patch_a64_adr(&view, (size_t)f->code_off, (int32_t)disp) != 0) {
                    snprintf(gen->error, sizeof(gen->error),
                             "zone relocation: ADR range error (code=0x%llx target=0x%llx)",
                             (unsigned long long)insn_va, (unsigned long long)target_va);
                    return -1;
                }
            }
        } else {
            uint64_t insn_va = code_va + f->code_off;
            int64_t disp = (int64_t)target_va - (int64_t)(insn_va + 4);
            if (disp < INT32_MIN || disp > INT32_MAX ||
                mc_patch_rel32(&view, (size_t)f->code_off, (int32_t)disp) != 0) {
                snprintf(gen->error, sizeof(gen->error),
                         "zone relocation: RIP-relative range error (code=0x%llx target=0x%llx)",
                         (unsigned long long)insn_va, (unsigned long long)target_va);
                return -1;
            }
        }
    }
    return 0;
}

uint64_t codegen_runtime_entry_offset(CodeGenerator *gen) {
    return (gen && gen->runtime && gen->runtime->has_runtime_entry)
               ? gen->runtime->runtime_entry_offset : 0;
}

uint64_t codegen_user_entry_offset(CodeGenerator *gen) {
    return (gen && gen->runtime) ? gen->runtime->user_entry_offset : 0;
}

const CodegenExternalCall *codegen_external_calls(CodeGenerator *gen,
                                                  size_t *count) {
    if (count) *count = 0;
    if (!gen || !gen->runtime) return NULL;
    if (count) *count = gen->runtime->call_count;
    return gen->runtime->calls;
}

const CodegenSymbol *codegen_symbols(CodeGenerator *gen, size_t *count) {
    if (count) *count = 0;
    if (!gen || !gen->runtime) return NULL;
    if (count) *count = gen->runtime->symbol_count;
    return gen->runtime->symbols;
}

const CodegenImport *codegen_imports(CodeGenerator *gen, size_t *count) {
    if (count) *count = 0;
    if (!gen || !gen->runtime) return NULL;
    if (count) *count = gen->runtime->import_count;
    return gen->runtime->imports;
}
