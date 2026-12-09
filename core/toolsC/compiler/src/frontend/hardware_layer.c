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
 * AethelOS Aethelium Compiler - Hardware Layer Implementation
 * 硬件层规范实现：物理寄存器、端口I/O、ABI门、形态置换、ISA直通、向量化
 */

#include "hardware_layer.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* =====================================================================
 * 内部数据结构与常量
 * ===================================================================== */

/* x86-64通用寄存器映射 */
static const struct {
    const char *name;
    uint64_t id;
    int size;
} GPR_MAP[] = {
    {"rax", 0, 8}, {"eax", 0, 4}, {"ax", 0, 2}, {"al", 0, 1},
    {"rbx", 3, 8}, {"ebx", 3, 4}, {"bx", 3, 2}, {"bl", 3, 1},
    {"rcx", 1, 8}, {"ecx", 1, 4}, {"cx", 1, 2}, {"cl", 1, 1},
    {"rdx", 2, 8}, {"edx", 2, 4}, {"dx", 2, 2}, {"dl", 2, 1},
    {"rsi", 6, 8}, {"esi", 6, 4}, {"si", 6, 2},
    {"rdi", 7, 8}, {"edi", 7, 4}, {"di", 7, 2},
    {"rbp", 5, 8}, {"ebp", 5, 4}, {"bp", 5, 2},
    {"rsp", 4, 8}, {"esp", 4, 4}, {"sp", 4, 2},
    {"r8", 8, 8}, {"r8d", 8, 4}, {"r8w", 8, 2}, {"r8b", 8, 1},
    {"r9", 9, 8}, {"r9d", 9, 4}, {"r9w", 9, 2}, {"r9b", 9, 1},
    {"r10", 10, 8}, {"r10d", 10, 4}, {"r10w", 10, 2}, {"r10b", 10, 1},
    {"r11", 11, 8}, {"r11d", 11, 4}, {"r11w", 11, 2}, {"r11b", 11, 1},
    {"r12", 12, 8}, {"r12d", 12, 4}, {"r12w", 12, 2}, {"r12b", 12, 1},
    {"r13", 13, 8}, {"r13d", 13, 4}, {"r13w", 13, 2}, {"r13b", 13, 1},
    {"r14", 14, 8}, {"r14d", 14, 4}, {"r14w", 14, 2}, {"r14b", 14, 1},
    {"r15", 15, 8}, {"r15d", 15, 4}, {"r15w", 15, 2}, {"r15b", 15, 1},
};

static const struct {
    const char *name;
    int id;
    int size;
} A64_GPR_MAP[] = {
    {"sp", 31, 8}, {"fp", 29, 8}, {"lr", 30, 8},
    {"x0", 0, 8}, {"x1", 1, 8}, {"x2", 2, 8}, {"x3", 3, 8},
    {"x4", 4, 8}, {"x5", 5, 8}, {"x6", 6, 8}, {"x7", 7, 8},
    {"x8", 8, 8}, {"x9", 9, 8}, {"x10", 10, 8}, {"x11", 11, 8},
    {"x12", 12, 8}, {"x13", 13, 8}, {"x14", 14, 8}, {"x15", 15, 8},
    {"x16", 16, 8}, {"x17", 17, 8}, {"x18", 18, 8}, {"x19", 19, 8},
    {"x20", 20, 8}, {"x21", 21, 8}, {"x22", 22, 8}, {"x23", 23, 8},
    {"x24", 24, 8}, {"x25", 25, 8}, {"x26", 26, 8}, {"x27", 27, 8},
    {"x28", 28, 8}, {"x29", 29, 8}, {"x30", 30, 8},
    {"w0", 0, 4}, {"w1", 1, 4}, {"w2", 2, 4}, {"w3", 3, 4},
    {"w4", 4, 4}, {"w5", 5, 4}, {"w6", 6, 4}, {"w7", 7, 4},
    {"w8", 8, 4}, {"w9", 9, 4}, {"w10", 10, 4}, {"w11", 11, 4},
    {"w12", 12, 4}, {"w13", 13, 4}, {"w14", 14, 4}, {"w15", 15, 4},
    {"w16", 16, 4}, {"w17", 17, 4}, {"w18", 18, 4}, {"w19", 19, 4},
    {"w20", 20, 4}, {"w21", 21, 4}, {"w22", 22, 4}, {"w23", 23, 4},
    {"w24", 24, 4}, {"w25", 25, 4}, {"w26", 26, 4}, {"w27", 27, 4},
    {"w28", 28, 4}, {"w29", 29, 4}, {"w30", 30, 4},
};

/* x86-64向量寄存器映射 */
static const struct {
    const char *name;
    int class;          /* 0=XMM(128), 1=YMM(256), 2=ZMM(512) */
    int id;
    int size_bits;
} VECTOR_REG_MAP[] = {
    {"xmm0", 0, 0, 128}, {"xmm1", 0, 1, 128}, {"xmm2", 0, 2, 128}, {"xmm3", 0, 3, 128},
    {"xmm4", 0, 4, 128}, {"xmm5", 0, 5, 128}, {"xmm6", 0, 6, 128}, {"xmm7", 0, 7, 128},
    {"xmm8", 0, 8, 128}, {"xmm9", 0, 9, 128}, {"xmm10", 0, 10, 128}, {"xmm11", 0, 11, 128},
    {"xmm12", 0, 12, 128}, {"xmm13", 0, 13, 128}, {"xmm14", 0, 14, 128}, {"xmm15", 0, 15, 128},
    {"ymm0", 1, 0, 256}, {"ymm1", 1, 1, 256}, {"ymm2", 1, 2, 256}, {"ymm3", 1, 3, 256},
    {"ymm4", 1, 4, 256}, {"ymm5", 1, 5, 256}, {"ymm6", 1, 6, 256}, {"ymm7", 1, 7, 256},
    {"ymm8", 1, 8, 256}, {"ymm9", 1, 9, 256}, {"ymm10", 1, 10, 256}, {"ymm11", 1, 11, 256},
    {"ymm12", 1, 12, 256}, {"ymm13", 1, 13, 256}, {"ymm14", 1, 14, 256}, {"ymm15", 1, 15, 256},
    {"zmm0", 2, 0, 512}, {"zmm1", 2, 1, 512}, {"zmm2", 2, 2, 512}, {"zmm3", 2, 3, 512},
    {"zmm4", 2, 4, 512}, {"zmm5", 2, 5, 512}, {"zmm6", 2, 6, 512}, {"zmm7", 2, 7, 512},
    {"zmm8", 2, 8, 512}, {"zmm9", 2, 9, 512}, {"zmm10", 2, 10, 512}, {"zmm11", 2, 11, 512},
    {"zmm12", 2, 12, 512}, {"zmm13", 2, 13, 512}, {"zmm14", 2, 14, 512}, {"zmm15", 2, 15, 512},
};

static const struct {
    const char *name;
    int class;
    int id;
    int size_bits;
} A64_VECTOR_REG_MAP[] = {
    {"v0", 0, 0, 128}, {"v1", 0, 1, 128}, {"v2", 0, 2, 128}, {"v3", 0, 3, 128},
    {"v4", 0, 4, 128}, {"v5", 0, 5, 128}, {"v6", 0, 6, 128}, {"v7", 0, 7, 128},
    {"v8", 0, 8, 128}, {"v9", 0, 9, 128}, {"v10", 0, 10, 128}, {"v11", 0, 11, 128},
    {"v12", 0, 12, 128}, {"v13", 0, 13, 128}, {"v14", 0, 14, 128}, {"v15", 0, 15, 128},
    {"v16", 0, 16, 128}, {"v17", 0, 17, 128}, {"v18", 0, 18, 128}, {"v19", 0, 19, 128},
    {"v20", 0, 20, 128}, {"v21", 0, 21, 128}, {"v22", 0, 22, 128}, {"v23", 0, 23, 128},
    {"v24", 0, 24, 128}, {"v25", 0, 25, 128}, {"v26", 0, 26, 128}, {"v27", 0, 27, 128},
    {"v28", 0, 28, 128}, {"v29", 0, 29, 128}, {"v30", 0, 30, 128}, {"v31", 0, 31, 128},
    {"q0", 0, 0, 128}, {"q1", 0, 1, 128}, {"q2", 0, 2, 128}, {"q3", 0, 3, 128},
    {"q4", 0, 4, 128}, {"q5", 0, 5, 128}, {"q6", 0, 6, 128}, {"q7", 0, 7, 128},
    {"q8", 0, 8, 128}, {"q9", 0, 9, 128}, {"q10", 0, 10, 128}, {"q11", 0, 11, 128},
    {"q12", 0, 12, 128}, {"q13", 0, 13, 128}, {"q14", 0, 14, 128}, {"q15", 0, 15, 128},
    {"q16", 0, 16, 128}, {"q17", 0, 17, 128}, {"q18", 0, 18, 128}, {"q19", 0, 19, 128},
    {"q20", 0, 20, 128}, {"q21", 0, 21, 128}, {"q22", 0, 22, 128}, {"q23", 0, 23, 128},
    {"q24", 0, 24, 128}, {"q25", 0, 25, 128}, {"q26", 0, 26, 128}, {"q27", 0, 27, 128},
    {"q28", 0, 28, 128}, {"q29", 0, 29, 128}, {"q30", 0, 30, 128}, {"q31", 0, 31, 128},
};

/* =====================================================================
 * 硬件上下文（环境）操作
 * ===================================================================== */

HardwareContext* hw_context_create(void) {
    HardwareContext *ctx = (HardwareContext *)malloc(sizeof(HardwareContext));
    if (!ctx) return NULL;
    
    memset(ctx, 0, sizeof(HardwareContext));
    
    ctx->bound_var_capacity = 64;
    ctx->bound_vars = (BoundVariable *)malloc(sizeof(BoundVariable) * ctx->bound_var_capacity);
    
    ctx->port_capacity = 32;
    ctx->port_bindings = (PortBinding *)malloc(sizeof(PortBinding) * ctx->port_capacity);
    
    ctx->mmio_capacity = 32;
    ctx->mmio_views = (MMIOView *)malloc(sizeof(MMIOView) * ctx->mmio_capacity);
    
    ctx->isa_cache_capacity = 128;
    ctx->isa_cache = (ISAInstruction *)malloc(sizeof(ISAInstruction) * ctx->isa_cache_capacity);
    
    ctx->vector_reg_capacity = 32;
    ctx->vector_regs = (BoundVectorRegister *)malloc(sizeof(BoundVectorRegister) * ctx->vector_reg_capacity);
    
    ctx->spill_offset = 0;
    ctx->in_morph_block = 0;
    ctx->morph_count = 0;
    
    return ctx;
}

void hw_context_destroy(HardwareContext *ctx) {
    if (!ctx) return;
    
    if (ctx->bound_vars) free(ctx->bound_vars);
    if (ctx->port_bindings) free(ctx->port_bindings);
    if (ctx->mmio_views) free(ctx->mmio_views);
    if (ctx->isa_cache) free(ctx->isa_cache);
    if (ctx->vector_regs) free(ctx->vector_regs);
    if (ctx->current_trap_frame) free(ctx->current_trap_frame);
    
    free(ctx);
}

/* =====================================================================
 * 物理寄存器绑定验证
 * ===================================================================== */

/**
 * 查找GPR映射
 */
static int hw_lookup_gpr(const char *reg_name, uint64_t *reg_id, int *size) {
    size_t gpr_count = sizeof(GPR_MAP) / sizeof(GPR_MAP[0]);
    for (size_t i = 0; i < gpr_count; i++) {
        if (strcmp(GPR_MAP[i].name, reg_name) == 0) {
            *reg_id = GPR_MAP[i].id;
            *size = GPR_MAP[i].size;
            return 1;
        }
    }
    for (size_t i = 0; i < sizeof(A64_GPR_MAP) / sizeof(A64_GPR_MAP[0]); i++) {
        if (strcmp(A64_GPR_MAP[i].name, reg_name) == 0) {
            *reg_id = (uint64_t)A64_GPR_MAP[i].id;
            *size = A64_GPR_MAP[i].size;
            return 1;
        }
    }
    return 0;
}

/**
 * 查找向量寄存器映射
 */
static int hw_lookup_vector_reg(const char *reg_name, int *reg_class, int *reg_id, int *size_bits) {
    size_t vec_count = sizeof(VECTOR_REG_MAP) / sizeof(VECTOR_REG_MAP[0]);
    for (size_t i = 0; i < vec_count; i++) {
        if (strcmp(VECTOR_REG_MAP[i].name, reg_name) == 0) {
            *reg_class = VECTOR_REG_MAP[i].class;
            *reg_id = VECTOR_REG_MAP[i].id;
            *size_bits = VECTOR_REG_MAP[i].size_bits;
            return 1;
        }
    }
    for (size_t i = 0; i < sizeof(A64_VECTOR_REG_MAP) / sizeof(A64_VECTOR_REG_MAP[0]); i++) {
        if (strcmp(A64_VECTOR_REG_MAP[i].name, reg_name) == 0) {
            *reg_class = A64_VECTOR_REG_MAP[i].class;
            *reg_id = A64_VECTOR_REG_MAP[i].id;
            *size_bits = A64_VECTOR_REG_MAP[i].size_bits;
            return 1;
        }
    }
    return 0;
}

int hw_validate_register_binding(HardwareContext *ctx, RegisterBinding *binding) {
    if (!ctx || !binding || !binding->reg_name) {
        return -1; /* 无效输入 */
    }
    
    /* 验证通用寄存器 */
    if (binding->reg_class == REG_CLASS_GPR) {
        uint64_t reg_id;
        int size;
        if (!hw_lookup_gpr(binding->reg_name, &reg_id, &size)) {
            return -2; /* 未知的通用寄存器 */
        }
        binding->reg_id = reg_id;
        binding->size_bytes = size;
        return 0;
    }
    
    /* 验证控制寄存器 */
    if (binding->reg_class == REG_CLASS_CONTROL) {
        if (strcmp(binding->reg_name, "cr0") == 0) {
            binding->reg_id = 0;
            binding->size_bytes = 8;
            return 0;
        } else if (strcmp(binding->reg_name, "cr3") == 0) {
            binding->reg_id = 3;
            binding->size_bytes = 8;
            return 0;
        } else if (strcmp(binding->reg_name, "cr4") == 0) {
            binding->reg_id = 4;
            binding->size_bytes = 8;
            return 0;
        }
        return -3; /* 未知的控制寄存器 */
    }
    
    return -4; /* 不支持的寄存器类别 */
}

/* =====================================================================
 * 端口I/O验证
 * ===================================================================== */

int hw_validate_port_io(HardwareContext *ctx, PortBinding *port_binding) {
    if (!ctx || !port_binding) {
        return -1; /* 无效输入 */
    }
    
    /* 验证端口号范围 */
    if (port_binding->port_number > 0xFFFF) {
        return -2; /* 端口号超出范围 */
    }
    
    /* 验证I/O模式 */
    if (port_binding->mode != IO_MODE_IN && port_binding->mode != IO_MODE_OUT && 
        port_binding->mode != IO_MODE_MMIO) {
        return -3; /* 无效的I/O模式 */
    }
    
    /* 验证元素大小合法性 */
    if (port_binding->element_size != 1 && port_binding->element_size != 2 && 
        port_binding->element_size != 4 && port_binding->element_size != 8) {
        return -4; /* 非法的元素大小 */
    }
    
    return 0; /* 验证成功 */
}

/* =====================================================================
 * 向量寄存器绑定
 * ===================================================================== */

int hw_bind_vector_register(HardwareContext *ctx, const char *reg_name, VectorType *vec_type) {
    if (!ctx || !reg_name || !vec_type) {
        return -1;
    }
    
    int reg_class;
    int reg_id;
    int size_bits;
    if (!hw_lookup_vector_reg(reg_name, &reg_class, &reg_id, &size_bits)) {
        return -2; /* 未知的向量寄存器 */
    }
    
    /* 检查容量，需要时扩展 */
    if (ctx->vector_reg_count >= ctx->vector_reg_capacity) {
        ctx->vector_reg_capacity *= 2;
        ctx->vector_regs = (BoundVectorRegister *)realloc(ctx->vector_regs,
                                                         sizeof(BoundVectorRegister) * ctx->vector_reg_capacity);
    }
    
    BoundVectorRegister *vreg = &ctx->vector_regs[ctx->vector_reg_count];
    vreg->reg_name = (char *)malloc(strlen(reg_name) + 1);
    strcpy(vreg->reg_name, reg_name);
    vreg->vec_type = *vec_type;
    vreg->vec_type.vector_size_bits = size_bits;
    vreg->vec_type.register_class = reg_class;
    vreg->is_bound = 1;
    
    ctx->vector_reg_count++;
    return 0;
}

/* =====================================================================
 * X86-64指令编码
 * ===================================================================== */

/**
 * 编码REX前缀
 * W=8字节操作数, R=寄存器扩展位, X=索引扩展位, B=寄存器/RM扩展位
 */
static unsigned char hw_encode_rex(int w, int r, int x, int b) {
    unsigned char rex = 0x40;
    if (w) rex |= 0x08;
    if (r) rex |= 0x04;
    if (x) rex |= 0x02;
    if (b) rex |= 0x01;
    return rex;
}

/**
 * 编码ModR/M字节
 */
static unsigned char hw_encode_modrm(int mod, int reg, int rm) {
    return ((mod & 0x3) << 6) | ((reg & 0x7) << 3) | (rm & 0x7);
}

int hw_x86_encode_instruction(X86Instruction *instr, unsigned char *output, int output_size) {
    if (!instr || !output || output_size < 15) {
        return -1;
    }
    
    int offset = 0;
    
    /* 生成REX前缀（如果需要） */
    if (instr->prefix != 0) {
        output[offset++] = instr->prefix;
    }
    
    /* 生成主操作码 */
    output[offset++] = instr->primary_opcode;
    
    /* 如果需要处理ModR/M字节 */
    if (instr->modRM_byte >= 0) {
        output[offset++] = instr->modRM_byte;
    }
    
    /* 处理位移（如果有） */
    if (instr->displacement_size > 0) {
        if (instr->displacement_size == 1) {
            output[offset++] = (unsigned char)(instr->displacement & 0xFF);
        } else if (instr->displacement_size == 2) {
            output[offset++] = (unsigned char)(instr->displacement & 0xFF);
            output[offset++] = (unsigned char)((instr->displacement >> 8) & 0xFF);
        } else if (instr->displacement_size == 4) {
            output[offset++] = (unsigned char)(instr->displacement & 0xFF);
            output[offset++] = (unsigned char)((instr->displacement >> 8) & 0xFF);
            output[offset++] = (unsigned char)((instr->displacement >> 16) & 0xFF);
            output[offset++] = (unsigned char)((instr->displacement >> 24) & 0xFF);
        }
    }
    
    /* 处理立即数（如果有） */
    if (instr->immediate_size > 0) {
        if (instr->immediate_size == 1) {
            output[offset++] = (unsigned char)(instr->immediate & 0xFF);
        } else if (instr->immediate_size == 2) {
            output[offset++] = (unsigned char)(instr->immediate & 0xFF);
            output[offset++] = (unsigned char)((instr->immediate >> 8) & 0xFF);
        } else if (instr->immediate_size == 4) {
            output[offset++] = (unsigned char)(instr->immediate & 0xFF);
            output[offset++] = (unsigned char)((instr->immediate >> 8) & 0xFF);
            output[offset++] = (unsigned char)((instr->immediate >> 16) & 0xFF);
            output[offset++] = (unsigned char)((instr->immediate >> 24) & 0xFF);
        } else if (instr->immediate_size == 8) {
            for (int i = 0; i < 8; i++) {
                output[offset++] = (unsigned char)((instr->immediate >> (i * 8)) & 0xFF);
            }
        }
    }
    
    return offset;
}

/* =====================================================================
 * 硬件约束检查
 * ===================================================================== */

int hw_check_constraints(HardwareContext *ctx, ISAInstruction *instr) {
    if (!ctx || !instr) {
        return -1;
    }
    
    /* 检查CPUID的约束：必须影响EAX, EBX, ECX, EDX */
    if (instr->opcode == ISA_CPUID) {
        /* 检查是否有其他操作可能使用这些寄存器 */
        for (int i = 0; i < ctx->bound_var_count; i++) {
            uint64_t reg_id = ctx->bound_vars[i].binding.reg_id;
            if (reg_id == 0 || reg_id == 3 || reg_id == 1 || reg_id == 2) {
                /* EAX(0), EBX(3), ECX(1), EDX(2) 将被破坏 */
                return -2; /* 约束冲突 */
            }
        }
    }
    
    /* 检查In/Out指令的约束：端口号必须是立即数或在DX中 */
    if (instr->opcode == ISA_SYSCALL || instr->opcode == ISA_SYSRET) {
        /* 系统调用指令会破坏RCX, R11 */
        /* 检查是否有变量绑定在这些寄存器上 */
        for (int i = 0; i < ctx->bound_var_count; i++) {
            uint64_t reg_id = ctx->bound_vars[i].binding.reg_id;
            if (reg_id == 1 || reg_id == 11) { /* RCX(1), R11(11) */
                return -3;
            }
        }
    }
    
    return 0; /* 无约束冲突 */
}

/* =====================================================================
 * 变量绑定管理
 * ===================================================================== */

int hw_add_bound_variable(HardwareContext *ctx, const char *var_name, RegisterBinding *binding) {
    if (!ctx || !var_name || !binding) {
        return -1;
    }
    
    /* 检查容量 */
    if (ctx->bound_var_count >= ctx->bound_var_capacity) {
        ctx->bound_var_capacity *= 2;
        ctx->bound_vars = (BoundVariable *)realloc(ctx->bound_vars,
                                                   sizeof(BoundVariable) * ctx->bound_var_capacity);
    }
    
    /* 验证绑定 */
    int validation_result = hw_validate_register_binding(ctx, binding);
    if (validation_result != 0) {
        return -2;
    }
    
    /* 添加到表中 */
    BoundVariable *bv = &ctx->bound_vars[ctx->bound_var_count];
    bv->var_name = (char *)malloc(strlen(var_name) + 1);
    strcpy(bv->var_name, var_name);
    bv->binding = *binding;
    bv->spill_offset = -1; /* 初始状态未溢出 */
    
    ctx->bound_var_count++;
    return 0;
}

BoundVariable* hw_get_bound_variable(HardwareContext *ctx, const char *var_name) {
    if (!ctx || !var_name) {
        return NULL;
    }
    
    for (int i = 0; i < ctx->bound_var_count; i++) {
        if (strcmp(ctx->bound_vars[i].var_name, var_name) == 0) {
            return &ctx->bound_vars[i];
        }
    }
    
    return NULL;
}

/* =====================================================================
 * ISA直通调用解析（占位符实现）
 * ===================================================================== */

ASTNode* hw_parse_isa_call(struct Parser *parser, HardwareContext *ctx) {
    /* 此函数将在parser中集成时具体实现 */
    /* 现在返回NULL作为占位符 */
    return NULL;
}

/* =====================================================================
 * 形态置换验证
 * ===================================================================== */

int hw_validate_morph(HardwareContext *ctx, MorphTarget *morph_target) {
    if (!ctx || !morph_target) {
        return -1;
    }
    
    /* 形态置换必须指定栈指针和指令指针 */
    if (!morph_target->stack_pointer || !morph_target->instruction_pointer) {
        return -2;
    }
    
    /* 如果是远跳转，需要指定目标段 */
    if (morph_target->is_far_jump && morph_target->target_segment == 0) {
        return -3;
    }
    
    /* 标记开始morph块处理 */
    ctx->in_morph_block = 1;
    ctx->morph_count++;
    
    return 0;
}

/* =====================================================================
 * ISA 操作码生成 (工业级实现)
 * ===================================================================== */

/**
 * 生成 ISA 操作的机器码
 * @param operation: ISA操作名称 ("syscall", "sysret", "cli", "sti" 等)
 * @param opcode_bytes: 输出缓冲区
 * @return: 生成的操作码字节数，或 -1 如果操作未识别
 */
int hw_generate_isa_opcode(const char *operation, uint8_t *opcode_bytes) {
    if (!operation || !opcode_bytes) return -1;
    
    /* x86-64 ISA 操作码映射 - 工业级完整实现 */
    
    /* SYSCALL / SYSRET 指令族 */
    if (strcmp(operation, "syscall") == 0) {
        /* SYSCALL: 0F 05 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x05;
        return 2;
    }
    if (strcmp(operation, "cpuid") == 0) {
        /* CPUID: 0F A2 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0xA2;
        return 2;
    }
    if (strcmp(operation, "sysretrestore") == 0) {
        /* 用户态 SYSRET 返回：R10 重新装入 [rbp-8] 的 PerCpu 指针，
         * 直接从 per-CPU 槽恢复 RCX/R11/RAX/RBP/RSP，再 swapgs+sysretq。
         * 全程不用 push/pop，因此不会踩用户栈 red zone，也不依赖编译器
         * 对 reg<> 赋值的保护序列。偏移与 PerCpu 结构体（packed）一致：
         * user/rsp=0x18, rcx=0x3c, r11=0x44, status=0x84, rbp=0x94。 */
        static const unsigned char seq[] = {
            0x4C,0x8B,0x55,0xF8,                         /* mov r10,[rbp-8] */
            0x49,0x8B,0x8E,0x3C,0x00,0x00,0x00,          /* mov rcx,[r10+0x3c] */
            0x4D,0x8B,0x9E,0x44,0x00,0x00,0x00,          /* mov r11,[r10+0x44] */
            0x49,0x8B,0x86,0x84,0x00,0x00,0x00,          /* mov rax,[r10+0x84] */
            0x49,0x8B,0xAE,0x94,0x00,0x00,0x00,          /* mov rbp,[r10+0x94] */
            0x49,0x8B,0xA6,0x18,0x00,0x00,0x00,          /* mov rsp,[r10+0x18] */
            0x0F,0x01,0xF8,                               /* swapgs */
            0x48,0x0F,0x07                                /* sysretq */
        };
        memcpy(opcode_bytes, seq, sizeof(seq));
        return (int)sizeof(seq);
    }
    if (strcmp(operation, "leave") == 0) {
        /* LEAVE: C9 —— mov rsp, rbp; pop rbp */
        opcode_bytes[0] = 0xC9;
        return 1;
    }
    if (strcmp(operation, "sysret") == 0 || strcmp(operation, "sysretq") == 0) {
        /* SYSRETQ: 48 0F 07 (REX.W + 0F 07) */
        opcode_bytes[0] = 0x48;
        opcode_bytes[1] = 0x0F;
        opcode_bytes[2] = 0x07;
        return 3;
    }
    
    /* 中断相关指令 */
    if (strcmp(operation, "iret") == 0 || strcmp(operation, "iretq") == 0) {
        /* IRETQ: 48 CF (REX.W + CF) */
        opcode_bytes[0] = 0x48;
        opcode_bytes[1] = 0xCF;
        return 2;
    }
    if (strcmp(operation, "iretd") == 0) {
        /* IRETD: CF */
        opcode_bytes[0] = 0xCF;
        return 1;
    }
    if (strcmp(operation, "int3") == 0) {
        /* INT 3: CC */
        opcode_bytes[0] = 0xCC;
        return 1;
    }
    if (strcmp(operation, "retf") == 0) {
        /* RETF: CB */
        opcode_bytes[0] = 0xCB;
        return 1;
    }
    
    /* 中断禁用/启用 */
    if (strcmp(operation, "cli") == 0) {
        /* CLI: FA */
        opcode_bytes[0] = 0xFA;
        return 1;
    }
    if (strcmp(operation, "sti") == 0) {
        /* STI: FB */
        opcode_bytes[0] = 0xFB;
        return 1;
    }
    
    /* TLB 操作 */
    if (strcmp(operation, "tlbflush") == 0) {
        /* INVLPG 伪指令: 0F 01 /7 （使用 TLB flush） */
        /* 这里用 MFENCE 代替作为内存屏障 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0xAE;
        opcode_bytes[2] = 0xF0;
        return 3;
    }
    
    /* 缓存指令 */
    if (strcmp(operation, "clflush") == 0) {
        /* CLFLUSH m8: 0F AE /7 */
        /* 需要操作数，这里返回错误 */
        return -1;
    }
    if (strcmp(operation, "clflushopt") == 0) {
        /* CLFLUSHOPT m8: 66 0F AE /7 */
        return -1;
    }
    if (strcmp(operation, "clwb") == 0) {
        /* CLWB m8: 66 0F AE /6 */
        return -1;
    }
    
    /* PREFETCH 系列 */
    if (strcmp(operation, "prefetchnta") == 0) {
        /* PREFETCHNTA m8: 0F 18 /0 */
        return -1;
    }
    if (strcmp(operation, "prefetcht0") == 0) {
        /* PREFETCHT0 m8: 0F 18 /1 */
        return -1;
    }
    if (strcmp(operation, "prefetcht1") == 0) {
        /* PREFETCHT1 m8: 0F 18 /2 */
        return -1;
    }
    if (strcmp(operation, "prefetcht2") == 0) {
        /* PREFETCHT2 m8: 0F 18 /3 */
        return -1;
    }
    
    /* WBINVD / INVD */
    if (strcmp(operation, "wbinvd") == 0) {
        /* WBINVD: 0F 09 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x09;
        return 2;
    }
    if (strcmp(operation, "invd") == 0) {
        /* INVD: 0F 08 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x08;
        return 2;
    }
    
    /* NOOP 及其变体 */
    if (strcmp(operation, "nop") == 0) {
        /* NOP: 90 */
        opcode_bytes[0] = 0x90;
        return 1;
    }
    if (strcmp(operation, "pause") == 0) {
        /* PAUSE: F3 90 */
        opcode_bytes[0] = 0xF3;
        opcode_bytes[1] = 0x90;
        return 2;
    }
    if (strcmp(operation, "call") == 0) {
        /* CALL RAX: FF D0
         * 约定：调用目标地址预先放入 RAX。*/
        opcode_bytes[0] = 0xFF;
        opcode_bytes[1] = 0xD0;
        return 2;
    }
    
    /* 内存屏障 */
    if (strcmp(operation, "mfence") == 0) {
        /* MFENCE: 0F AE F0 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0xAE;
        opcode_bytes[2] = 0xF0;
        return 3;
    }
    if (strcmp(operation, "lfence") == 0) {
        /* LFENCE: 0F AE E8 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0xAE;
        opcode_bytes[2] = 0xE8;
        return 3;
    }
    if (strcmp(operation, "sfence") == 0) {
        /* SFENCE: 0F AE F8 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0xAE;
        opcode_bytes[2] = 0xF8;
        return 3;
    }
    
    /* MONITOR / MWAIT */
    if (strcmp(operation, "monitor") == 0) {
        /* MONITOR: 0F 01 C8 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xC8;
        return 3;
    }
    if (strcmp(operation, "mwait") == 0) {
        /* MWAIT: 0F 01 C9 */
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xC9;
        return 3;
    }
    
    /* HLT - 停止处理器 */
    if (strcmp(operation, "hlt") == 0) {
        opcode_bytes[0] = 0xF4;
        return 1;
    }

    /* BIOS/boot 常用指令（无参数形式） */
    if (strcmp(operation, "xoraxax") == 0 || strcmp(operation, "xoreaxeax") == 0) {
        opcode_bytes[0] = 0x31;
        opcode_bytes[1] = 0xC0;
        return 2;
    }
    if (strcmp(operation, "movdsax") == 0) {
        opcode_bytes[0] = 0x8E;
        opcode_bytes[1] = 0xD8;
        return 2;
    }
    if (strcmp(operation, "movesax") == 0) {
        opcode_bytes[0] = 0x8E;
        opcode_bytes[1] = 0xC0;
        return 2;
    }
    if (strcmp(operation, "movfsax") == 0) {
        opcode_bytes[0] = 0x8E;
        opcode_bytes[1] = 0xE0;
        return 2;
    }
    if (strcmp(operation, "movgsax") == 0) {
        opcode_bytes[0] = 0x8E;
        opcode_bytes[1] = 0xE8;
        return 2;
    }
    if (strcmp(operation, "movssax") == 0) {
        opcode_bytes[0] = 0x8E;
        opcode_bytes[1] = 0xD0;
        return 2;
    }
    if (strcmp(operation, "pushad") == 0) {
        opcode_bytes[0] = 0x60;
        return 1;
    }
    if (strcmp(operation, "popad") == 0) {
        opcode_bytes[0] = 0x61;
        return 1;
    }
    if (strcmp(operation, "cld") == 0) {
        opcode_bytes[0] = 0xFC;
        return 1;
    }
    if (strcmp(operation, "std") == 0) {
        opcode_bytes[0] = 0xFD;
        return 1;
    }
    if (strcmp(operation, "rdtsc") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x31;
        return 2;
    }
    
    /* farjmp32: 64-bit Long Mode → 32-bit Compatibility Mode far jump
     * Uses call/pop trick to get RIP, then push CS + target + retf.
     * Generated sequence:
     *   E8 00 00 00 00    call $+5          ; push next RIP
     *   58                pop rax           ; RAX = RIP of this instr
     *   48 83 C0 0A       add rax, 10       ; RAX += 10 → target after retf
     *   6A 08             push 8            ; 32-bit CS selector
     *   50                push rax          ; target RIP
     *   48 CB             retf              ; far return → 32-bit mode
     */
    if (strcmp(operation, "farjmp32") == 0) {
        int pos = 0;
        opcode_bytes[pos++] = 0xE8;  /* call rel32 */
        opcode_bytes[pos++] = 0x00;
        opcode_bytes[pos++] = 0x00;
        opcode_bytes[pos++] = 0x00;
        opcode_bytes[pos++] = 0x00;  /* displacement = 0 → call next instruction */
        opcode_bytes[pos++] = 0x58;  /* pop rax */
        opcode_bytes[pos++] = 0x48;  /* REX.W */
        opcode_bytes[pos++] = 0x83;  /* add r64, imm8 */
        opcode_bytes[pos++] = 0xC0;  /* ModRM: rax */
        opcode_bytes[pos++] = 0x0A;  /* imm8 = 10 */
        opcode_bytes[pos++] = 0x6A;  /* push imm8 */
        opcode_bytes[pos++] = 0x08;  /* 32-bit code segment selector */
        opcode_bytes[pos++] = 0x50;  /* push rax */
        opcode_bytes[pos++] = 0x48;  /* REX.W */
        opcode_bytes[pos++] = 0xCB;  /* retf */
        return pos;
    }
    if (strcmp(operation, "rdpmc") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x33;
        return 2;
    }

    /* =================================================================
     * AethelOS 工业级扩展：原子操作与位操作 ISA 指令
     * 为 SRBM 三级基数位图矩阵、TL-PFR 无锁储蓄池、SERA 熵随机化
     * 提供底层硬件级机器码生成能力。扩展点经 mc_emit_stmt 的
     * AST_HW_ISA_CALL 通用 fallback 路径直接输出原始字节。
     * ================================================================= */

    /* RDRAND rbx: 0F C7 F3
     * 读取硬件随机数发生器，结果存入 RBX，CF 标志位指示成功。
     * 用于 SERA 空间熵随机化分配机制。 */
    if (strcmp(operation, "rdrand") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0xC7;
        opcode_bytes[2] = 0xF3;
        return 3;
    }

    /* RDSEED rbx: 0F C7 FB
     * 读取硬件种子发生器（比 RDRAND 熵更高），结果存入 RBX。
     * 用于高安全 A-Instance 的 AethelID 生成。 */
    if (strcmp(operation, "rdseed") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0xC7;
        opcode_bytes[2] = 0xFB;
        return 3;
    }

    /* POPCNT rax, rax: F3 48 0F B8 C0
     * 统计 RAX 中置位数量，结果存入 RAX。
     * 用于 SRBM 位图的空闲页计数与超块利用率统计。 */
    if (strcmp(operation, "popcount") == 0) {
        opcode_bytes[0] = 0xF3;
        opcode_bytes[1] = 0x48;
        opcode_bytes[2] = 0x0F;
        opcode_bytes[3] = 0xB8;
        opcode_bytes[4] = 0xC0;
        return 5;
    }

    /* BSF rax, rax: 48 0F BC C0
     * 位扫描前向：找到 RAX 中首个置位位的位置，存入 RAX。
     * 若 RAX 为 0 则 ZF=1。用于 SRBM L1/L2/L3 位图快速定位空闲帧。 */
    if (strcmp(operation, "bitforward") == 0) {
        opcode_bytes[0] = 0x48;
        opcode_bytes[1] = 0x0F;
        opcode_bytes[2] = 0xBC;
        opcode_bytes[3] = 0xC0;
        return 4;
    }

    /* BSR rax, rax: 48 0F BD C0
     * 位扫描反向：找到 RAX 中末个置位位的位置，存入 RAX。
     * 用于 SRBM 反向扫描以实现高熵离散分配。 */
    if (strcmp(operation, "bitreverse") == 0) {
        opcode_bytes[0] = 0x48;
        opcode_bytes[1] = 0x0F;
        opcode_bytes[2] = 0xBD;
        opcode_bytes[3] = 0xC0;
        return 4;
    }

    /* LZCNT rax, rax: F3 48 0F BD C0
     * 前导零计数：统计 RAX 中前导零数量，存入 RAX。
     * 用于 SRBM 位图的快速空闲区域定位。 */
    if (strcmp(operation, "leadzero") == 0) {
        opcode_bytes[0] = 0xF3;
        opcode_bytes[1] = 0x48;
        opcode_bytes[2] = 0x0F;
        opcode_bytes[3] = 0xBD;
        opcode_bytes[4] = 0xC0;
        return 5;
    }

    /* TZCNT rax, rax: F3 48 0F BC C0
     * 尾随零计数：统计 RAX 中尾随零数量，存入 RAX。
     * 用于 SRBM 位图的精确空闲位偏移计算。 */
    if (strcmp(operation, "trailzero") == 0) {
        opcode_bytes[0] = 0xF3;
        opcode_bytes[1] = 0x48;
        opcode_bytes[2] = 0x0F;
        opcode_bytes[3] = 0xBC;
        opcode_bytes[4] = 0xC0;
        return 5;
    }

    /* =================================================================
     * T2.5（HANDOVER §4.5，Q3 裁定 (a)）：M2 所需的特权/能力指令
     *
     * 这些操作名在 Day-1 审计（compiler-matrix §(d)）中**不存在**，而 M2 的
     * GDT/TSS/IST/SYSCALL/XSAVE/PKRU 路径全部依赖它们。每个操作名都配
     * tests/compiler/corpus/isa/<op>.ae 的逐字节黄金测试。
     *
     * 约定：无操作数的指令只作用于体系结构固定寄存器（与本文件已有的
     * cpuid/rdtsc 一致），由调用方用 reg<"..."> 别名或普通变量预置。
     * ================================================================= */

    /* SWAPGS: 0F 01 F8 —— 交换 GS.base 与 IA32_KERNEL_GS_BASE。
     * SYSCALL 入口换到 per-CPU 结构、SYSRET 出口换回用户 GS 的唯一手段。 */
    if (strcmp(operation, "swapgs") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xF8;
        return 3;
    }

    /* MSR 访问：复用本文件早已存在但**从未接线**的 hw_generate_rdmsr/wrmsr
     * （compiler-matrix §(d) 记为不可达）。约定与 x86 一致：
     *   ECX = MSR 索引，EDX:EAX = 值。 */
    if (strcmp(operation, "rdmsr") == 0) {
        return hw_generate_rdmsr(opcode_bytes);
    }
    if (strcmp(operation, "wrmsr") == 0) {
        return hw_generate_wrmsr(opcode_bytes);
    }

    /* XGETBV: 0F 01 D0 —— ECX 选择 XCR，结果在 EDX:EAX（T2.8 探测 XCR0）。 */
    if (strcmp(operation, "xgetbv") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xD0;
        return 3;
    }

    /* XSETBV: 0F 01 D1 —— ECX 选择 XCR，值取自 EDX:EAX（T2.8 启用 AVX/PKRU）。 */
    if (strcmp(operation, "xsetbv") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xD1;
        return 3;
    }

    /* RDPKRU: 0F 01 EE —— ECX 必须为 0，当前 PKRU 读入 EDX:EAX。
     * 与已有的 wrpkru 配对，用于 T5.4/PDSM 的"写入后回读自证"。 */
    if (strcmp(operation, "rdpkru") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xEE;
        return 3;
    }

    /* RDTSCP: 0F 01 F9 —— EDX:EAX = TSC，ECX = 处理器序号（带序列化语义）。 */
    if (strcmp(operation, "rdtscp") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xF9;
        return 3;
    }

    /* CLAC: 0F 01 CA —— 清除 RFLAGS.AC（SMAP 关闭窗口的开始）。 */
    if (strcmp(operation, "clac") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xCA;
        return 3;
    }

    /* STAC: 0F 01 CB —— 置位 RFLAGS.AC（SMAP 允许窗口）。 */
    if (strcmp(operation, "stac") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x01;
        opcode_bytes[2] = 0xCB;
        return 3;
    }

    /* UD2: 0F 0B —— 保证触发 #UD(6) 的未定义指令。
     *
     * 存在的理由：异常自测（T2.3）必须能**确定性地**触发向量 6。软件没有
     * 任何"故意执行非法指令"的手段，而恰好拼出一段垃圾字节是不可复现的
     * （不同编码/不同 CPU 可能变成合法指令）。UD2 是 Intel/AMD 共同保证
     * 永远非法的编码，因此它是唯一可移植的 #UD 触发点。
     *
     * 注意 #UD 是 **fault** 而非 trap：硬件压入的 RIP 指向 UD2 自身，若原样
     * iretq 会无限重复。因此自测的恢复路径**不依赖指令长度**，而是把
     * frame.rip 直接改写为一个预先登记的恢复地址（见 iyabnormal.ae）。 */
    /* JMP RAX: FF E0 —— 跳转到 RAX 指向的地址。
     *
     * 用途（R-39）：SYSCALL 在 Ring 0 内部的返回路径。SYSRET 永远回 Ring 3
     * （CS = STAR.SYSRET_CS+16|3），IRETQ 又需要一个"位置恰好为 user_rsp-24"的帧，
     * 而那正好与会通过编译器序言建立自身局部区的入口帧重叠。
     * 因此 Ring 0 路径改为：恢复 RBP、把 RSP 还原到调用者、再 jmp 回返回地址。 */
    if (strcmp(operation, "jmp") == 0) {
        opcode_bytes[0] = 0xFF;
        opcode_bytes[1] = 0xE0;
        return 2;
    }

    if (strcmp(operation, "ud2") == 0) {
        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x0B;
        return 2;
    }

    /* STR AX: 66 0F 00 C8 —— 读取任务寄存器 TR 到 AX。
     * ModRM: mod=11, reg=001(/1), rm=000；`66` 是 16 位操作数宽度前缀
     * （没有它 `0F 00 C8` 是 `str eax`）。NASM 交叉核对确认。
     * T2.1 验收要求内核能自证 TR 已指向 TSS（gdb 之外的运行时证据）。 */
    if (strcmp(operation, "str") == 0) {
        opcode_bytes[0] = 0x66;
        opcode_bytes[1] = 0x0F;
        opcode_bytes[2] = 0x00;
        opcode_bytes[3] = 0xC8;
        return 4;
    }

    /* RDGSBASE RAX: F3 48 0F AE C8 —— GS.base 读入 RAX（per-CPU 结构访问的快路径）。
     * 扩展位是 /1（不是 /0：/0 是 RDFSBASE，/2、/3 是 WRFSBASE/WRGSBASE）；
     * REX.W 决定 64 位操作数。首版实现用了 /0 且漏了 REX.W，是 NASM 交叉核对
     * 抓出来的真实编码错误。 */
    if (strcmp(operation, "rdgsbase") == 0) {
        opcode_bytes[0] = 0xF3;
        opcode_bytes[1] = 0x48;
        opcode_bytes[2] = 0x0F;
        opcode_bytes[3] = 0xAE;
        opcode_bytes[4] = 0xC8;
        return 5;
    }

    /* WRGSBASE RAX: F3 48 0F AE D8 —— RAX 写入 GS.base（扩展位 /3）。 */
    if (strcmp(operation, "wrgsbase") == 0) {
        opcode_bytes[0] = 0xF3;
        opcode_bytes[1] = 0x48;
        opcode_bytes[2] = 0x0F;
        opcode_bytes[3] = 0xAE;
        opcode_bytes[4] = 0xD8;
        return 5;
    }

    /* 未识别的操作 */
    return -1;
}

/* =====================================================================
 * CPU控制寄存器访问机器码生成
 * 格式：MOV R64, CRx 或 MOV CRx, R64
 * ===================================================================== */

int hw_generate_control_reg_read(const char *cr_name, uint8_t *opcode_bytes) {
    uint8_t cr_id;
    
    /* 识别控制寄存器编号 */
    if (strcmp(cr_name, "CR0") == 0 || strcmp(cr_name, "cr0") == 0) {
        cr_id = 0;
    } else if (strcmp(cr_name, "CR2") == 0 || strcmp(cr_name, "cr2") == 0) {
        cr_id = 2;
    } else if (strcmp(cr_name, "CR3") == 0 || strcmp(cr_name, "cr3") == 0 ||
               strcmp(cr_name, "PTCR") == 0 || strcmp(cr_name, "ptcr") == 0) {
        cr_id = 3;
    } else if (strcmp(cr_name, "CR4") == 0 || strcmp(cr_name, "cr4") == 0) {
        cr_id = 4;
    } else if (strcmp(cr_name, "CR8") == 0 || strcmp(cr_name, "cr8") == 0) {
        cr_id = 8;
    } else {
        return -1;  /* 不支持的控制寄存器 */
    }
    
    /* MOV RAX, CRx: 0F 20 C0 | cr_id << 3
     * REX.W前缀: 0x48
     * 操作码: 0F 20
     * ModRM: C0 (reg=rax, rm=rax)，但reg字段用作cr_id
     */
    int offset = 0;
    
    opcode_bytes[offset++] = 0x48;  /* REX.W */
    opcode_bytes[offset++] = 0x0F;  /* Escape */
    opcode_bytes[offset++] = 0x20;  /* MOV r64, CRx */
    opcode_bytes[offset++] = 0xC0 | (cr_id << 3);  /* ModRM: destination = RAX, source = CRx */
    
    return offset;
}

int hw_generate_control_reg_write(const char *cr_name, uint8_t *opcode_bytes) {
    uint8_t cr_id;
    
    /* 识别控制寄存器编号 */
    if (strcmp(cr_name, "CR0") == 0 || strcmp(cr_name, "cr0") == 0) {
        cr_id = 0;
    } else if (strcmp(cr_name, "CR2") == 0 || strcmp(cr_name, "cr2") == 0) {
        cr_id = 2;
    } else if (strcmp(cr_name, "CR3") == 0 || strcmp(cr_name, "cr3") == 0 ||
               strcmp(cr_name, "PTCR") == 0 || strcmp(cr_name, "ptcr") == 0) {
        cr_id = 3;
    } else if (strcmp(cr_name, "CR4") == 0 || strcmp(cr_name, "cr4") == 0) {
        cr_id = 4;
    } else if (strcmp(cr_name, "CR8") == 0 || strcmp(cr_name, "cr8") == 0) {
        cr_id = 8;
    } else {
        return -1;
    }
    
    /* MOV CRx, RAX: 0F 22 C0 | cr_id << 3
     * REX.W前缀: 0x48
     * 操作码: 0F 22
     * ModRM: C0 (reg=rax, rm=rax)，但reg字段用作cr_id
     */
    int offset = 0;
    
    opcode_bytes[offset++] = 0x48;  /* REX.W */
    opcode_bytes[offset++] = 0x0F;  /* Escape */
    opcode_bytes[offset++] = 0x22;  /* MOV CRx, r64 */
    opcode_bytes[offset++] = 0xC0 | (cr_id << 3);  /* ModRM: source = RAX, dest = CRx */
    
    return offset;
}

/* =====================================================================
 * CPU RFLAGS位操作机器码生成
 * ===================================================================== */

int hw_generate_flag_read(uint8_t *opcode_bytes) {
    /* PUSHFQ; POP RAX
     * 读取所有RFLAGS到RAX
     */
    int offset = 0;
    
    opcode_bytes[offset++] = 0x9C;  /* PUSHFQ */
    opcode_bytes[offset++] = 0x58;  /* POP RAX */
    
    return offset;
}

int hw_generate_flag_write(uint8_t *opcode_bytes) {
    /* PUSH RAX; POPFQ
     * 从RAX写入所有RFLAGS
     */
    int offset = 0;
    
    opcode_bytes[offset++] = 0x50;  /* PUSH RAX */
    opcode_bytes[offset++] = 0x9D;  /* POPFQ */
    
    return offset;
}

int hw_generate_cli(uint8_t *opcode_bytes) {
    /* CLI: 禁用中断 (清除IF位) */
    opcode_bytes[0] = 0xFA;
    return 1;
}

int hw_generate_sti(uint8_t *opcode_bytes) {
    /* STI: 启用中断 (设置IF位) */
    opcode_bytes[0] = 0xFB;
    return 1;
}

/* =====================================================================
 * 参数化ISA指令机器码生成（需要参数）
 * ===================================================================== */

int hw_generate_lgdt(uint8_t *opcode_bytes) {
    /* LGDT m16&64: 0F 01 /2
     * 假设操作数在[RSI]（指针寄存器）
     * M16&64格式：2字节大小 + 8字节基址
     */
    int offset = 0;
    
    opcode_bytes[offset++] = 0x0F;  /* Escape */
    opcode_bytes[offset++] = 0x01;  /* Group 1 */
    opcode_bytes[offset++] = 0x1E;  /* ModRM: /2, [RSI] (indirect memory) */
    
    return offset;
}

int hw_generate_lidt(uint8_t *opcode_bytes) {
    /* LIDT m16&64: 0F 01 /3
     * 假设操作数在[RSI]
     */
    int offset = 0;
    
    opcode_bytes[offset++] = 0x0F;  /* Escape */
    opcode_bytes[offset++] = 0x01;  /* Group 1 */
    opcode_bytes[offset++] = 0x1F;  /* ModRM: /3, [RSI] */
    
    return offset;
}

int hw_generate_cpuid(uint8_t *opcode_bytes) {
    /* CPUID
     * EAX = 要查询的CPUID叶子
     * 返回值在EAX, EBX, ECX, EDX中
     */
    opcode_bytes[0] = 0x0F;
    opcode_bytes[1] = 0xA2;
    return 2;
}

int hw_generate_clflush(uint8_t *opcode_bytes) {
    /* CLFLUSH m8: 0F AE /7
     * 清除数据高速缓存行
     */
    int offset = 0;
    
    opcode_bytes[offset++] = 0x0F;  /* Escape */
    opcode_bytes[offset++] = 0xAE;  /* CLFLUSH/CLFLUSHOPT group */
    opcode_bytes[offset++] = 0x3E;  /* ModRM: /7, [RSI] */
    
    return offset;
}

/* =====================================================================
 * MSR（模型特定寄存器）访问
 * ===================================================================== */

int hw_generate_rdmsr(uint8_t *opcode_bytes) {
    /* RDMSR: 从MSR读取
     * EAX = 低32位, EDX = 高32位
     * ECX = MSR索引
     */
    opcode_bytes[0] = 0x0F;
    opcode_bytes[1] = 0x32;
    return 2;
}

int hw_generate_wrmsr(uint8_t *opcode_bytes) {
    /* WRMSR: 写入MSR
     * EAX = 低32位, EDX = 高32位
     * ECX = MSR索引
     */
    opcode_bytes[0] = 0x0F;
    opcode_bytes[1] = 0x30;
    return 2;
}

int hw_generate_rdtsc(uint8_t *opcode_bytes) {
    /* RDTSC: 读取时间戳计数器
     * 返回值在EDX:EAX中
     */
    opcode_bytes[0] = 0x0F;
    opcode_bytes[1] = 0x31;
    return 2;
}

int hw_generate_rdpmc(uint8_t *opcode_bytes) {
    /* RDPMC: 读取性能监视计数器
     * ECX = 计数器索引
     * 返回值在EDX:EAX中
     */
    opcode_bytes[0] = 0x0F;
    opcode_bytes[1] = 0x33;
    return 2;
}
