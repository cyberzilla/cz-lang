#include "backend.h"
#include "regalloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * AAPCS64 (ARM64) Emitter for Linux AArch64 (ELF64, zero-CRT, GAS syntax).
 * Calling convention (blueprint §5.3):
 *   - Integer/pointer arguments: x0..x7 (8 registers), overflow on stack at [sp + 8*k]
 *   - Float/double arguments:    s0..s7 / d0..d7 (8 registers)
 *   - Return value:              x0 / s0 / d0; indirect sret pointer in x8
 *   - Frame pointer / Link reg:  x29 (fp) / x30 (lr), SP strictly 16-byte aligned
 *   - Scratch registers:         x9..x12, x16, x17
 */

static size_t align_up(size_t value, size_t align) {
    if (align <= 1u) return value;
    size_t mask = align - 1u;
    return (value + mask) & ~mask;
}

static uint32_t type_slot_size(const Type *t) {
    if (!t || t->size == 0) return 8u;
    return t->size;
}

static uint32_t type_slot_align(const Type *t) {
    if (!t || t->align == 0) return 8u;
    return t->align > 8u ? 8u : t->align;
}

static void emit_mov_imm64(StrBuf *out, const char *reg64, uint64_t val) {
    uint16_t p0 = (uint16_t)(val & 0xFFFFu);
    uint16_t p1 = (uint16_t)((val >> 16) & 0xFFFFu);
    uint16_t p2 = (uint16_t)((val >> 32) & 0xFFFFu);
    uint16_t p3 = (uint16_t)((val >> 48) & 0xFFFFu);
    strbuf_push_fmt(out, "    movz %s, #%u\n", reg64, (unsigned)p0);
    if (p1) strbuf_push_fmt(out, "    movk %s, #%u, lsl #16\n", reg64, (unsigned)p1);
    if (p2) strbuf_push_fmt(out, "    movk %s, #%u, lsl #32\n", reg64, (unsigned)p2);
    if (p3) strbuf_push_fmt(out, "    movk %s, #%u, lsl #48\n", reg64, (unsigned)p3);
}

/* Compute reg64 = x29 - neg_off without hitting ARM64 immediate range limits. */
static void emit_addr_fp(StrBuf *out, const char *reg64, size_t neg_off) {
    if (neg_off == 0) {
        strbuf_push_fmt(out, "    mov %s, x29\n", reg64);
    } else if (neg_off <= 4095u) {
        strbuf_push_fmt(out, "    sub %s, x29, #%zu\n", reg64, neg_off);
    } else {
        emit_mov_imm64(out, "x17", (uint64_t)neg_off);
        strbuf_push_fmt(out, "    sub %s, x29, x17\n", reg64);
    }
}

static void emit_sym_addr(StrBuf *out, const char *reg64, const char *sym) {
    strbuf_push_fmt(out, "    adrp %s, %s\n", reg64, sym);
    strbuf_push_fmt(out, "    add %s, %s, :lo12:%s\n", reg64, reg64, sym);
}

static void emit_copy_mem(StrBuf *out, const char *dst_reg, const char *src_reg, uint32_t size) {
    uint32_t off = 0;
    while (off + 8u <= size) {
        strbuf_push_fmt(out, "    ldr x12, [%s, #%u]\n    str x12, [%s, #%u]\n", src_reg, off, dst_reg, off);
        off += 8u;
    }
    if (off + 4u <= size) {
        strbuf_push_fmt(out, "    ldr w12, [%s, #%u]\n    str w12, [%s, #%u]\n", src_reg, off, dst_reg, off);
        off += 4u;
    }
    if (off + 2u <= size) {
        strbuf_push_fmt(out, "    ldrh w12, [%s, #%u]\n    strh w12, [%s, #%u]\n", src_reg, off, dst_reg, off);
        off += 2u;
    }
    if (off + 1u <= size) {
        strbuf_push_fmt(out, "    ldrb w12, [%s, #%u]\n    strb w12, [%s, #%u]\n", src_reg, off, dst_reg, off);
    }
}

static void emit_zero_mem(StrBuf *out, const char *dst_reg, uint32_t size) {
    uint32_t off = 0;
    while (off + 8u <= size) { strbuf_push_fmt(out, "    str xzr, [%s, #%u]\n", dst_reg, off); off += 8u; }
    if (off + 4u <= size)    { strbuf_push_fmt(out, "    str wzr, [%s, #%u]\n", dst_reg, off); off += 4u; }
    if (off + 2u <= size)    { strbuf_push_fmt(out, "    strh wzr, [%s, #%u]\n", dst_reg, off); off += 2u; }
    if (off + 1u <= size)    { strbuf_push_fmt(out, "    strb wzr, [%s, #%u]\n", dst_reg, off); }
}

static void emit_load_scalar_addr(StrBuf *out, const char *reg64, const char *reg32, const Type *t, const char *addr_reg) {
    uint32_t sz = type_slot_size(t);
    bool is_signed = t && !type_is_float(t) ? t->is_signed : false;
    if (sz == 1u) {
        strbuf_push_fmt(out, "    %s %s, [%s]\n", is_signed ? "ldrsb" : "ldrb", is_signed ? reg64 : reg32, addr_reg);
    } else if (sz == 2u) {
        strbuf_push_fmt(out, "    %s %s, [%s]\n", is_signed ? "ldrsh" : "ldrh", is_signed ? reg64 : reg32, addr_reg);
    } else if (sz == 4u) {
        strbuf_push_fmt(out, "    %s %s, [%s]\n", is_signed ? "ldrsw" : "ldr", is_signed ? reg64 : reg32, addr_reg);
    } else {
        strbuf_push_fmt(out, "    ldr %s, [%s]\n", reg64, addr_reg);
    }
}

static void emit_store_scalar_addr(StrBuf *out, const char *reg64, const char *reg32, const Type *t, const char *addr_reg) {
    uint32_t sz = type_slot_size(t);
    if (sz == 1u)      strbuf_push_fmt(out, "    strb %s, [%s]\n", reg32, addr_reg);
    else if (sz == 2u) strbuf_push_fmt(out, "    strh %s, [%s]\n", reg32, addr_reg);
    else if (sz == 4u) strbuf_push_fmt(out, "    str %s, [%s]\n", reg32, addr_reg);
    else               strbuf_push_fmt(out, "    str %s, [%s]\n", reg64, addr_reg);
}

static void emit_load_slot(StrBuf *out, const char *reg64, const char *reg32, const Type *t, size_t neg_off) {
    emit_addr_fp(out, "x16", neg_off);
    emit_load_scalar_addr(out, reg64, reg32, t, "x16");
}

static void emit_store_slot(StrBuf *out, const char *reg64, const char *reg32, const Type *t, size_t neg_off) {
    emit_addr_fp(out, "x16", neg_off);
    emit_store_scalar_addr(out, reg64, reg32, t, "x16");
}

static int8_t slot_reg(const RegAllocResult *ra, int32_t slot_id) {
    if (!ra || !ra->slot_reg || slot_id < 0) return -1;
    return ra->slot_reg[slot_id];
}

static void emit_load_slot_ra(
    StrBuf *out, const RegAllocResult *ra, const size_t *offsets,
    int32_t slot_id, const Type *t, const char *dst64, const char *dst32
) {
    int8_t r = slot_reg(ra, slot_id);
    if (r >= 0) {
        const char *rn = regalloc_arm64_name64(r);
        if (strcmp(dst64, rn) != 0) strbuf_push_fmt(out, "    mov %s, %s\n", dst64, rn);
        return;
    }
    emit_load_slot(out, dst64, dst32, t, offsets[slot_id]);
}

static void emit_store_slot_ra(
    StrBuf *out, const RegAllocResult *ra, const size_t *offsets,
    int32_t slot_id, const Type *t, const char *src64, const char *src32
) {
    int8_t r = slot_reg(ra, slot_id);
    if (r >= 0) {
        const char *rn = regalloc_arm64_name64(r);
        if (strcmp(rn, src64) != 0) strbuf_push_fmt(out, "    mov %s, %s\n", rn, src64);
        return;
    }
    emit_store_slot(out, src64, src32, t, offsets[slot_id]);
}

static void emit_load_fp(StrBuf *out, uint32_t idx, const Type *t, size_t neg_off) {
    emit_addr_fp(out, "x16", neg_off);
    if (t && t->kind == TY_F32) strbuf_push_fmt(out, "    ldr s%u, [x16]\n", idx);
    else                        strbuf_push_fmt(out, "    ldr d%u, [x16]\n", idx);
}

static void emit_store_fp(StrBuf *out, uint32_t idx, const Type *t, size_t neg_off) {
    emit_addr_fp(out, "x16", neg_off);
    if (t && t->kind == TY_F32) strbuf_push_fmt(out, "    str s%u, [x16]\n", idx);
    else                        strbuf_push_fmt(out, "    str d%u, [x16]\n", idx);
}

static void emit_narrow_x9(StrBuf *out, const Type *t) {
    if (!t || type_is_aggregate(t) || type_is_float(t)) return;
    switch (t->kind) {
        case TY_BOOL: strbuf_push_cstr(out, "    cmp x9, #0\n    cset w9, ne\n"); break;
        case TY_I8:   strbuf_push_cstr(out, "    sxtb x9, w9\n"); break;
        case TY_U8:   strbuf_push_cstr(out, "    uxtb w9, w9\n"); break;
        case TY_I16:  strbuf_push_cstr(out, "    sxth x9, w9\n"); break;
        case TY_U16:  strbuf_push_cstr(out, "    uxth w9, w9\n"); break;
        case TY_I32:  strbuf_push_cstr(out, "    sxtw x9, w9\n"); break;
        case TY_U32:  strbuf_push_cstr(out, "    mov w9, w9\n"); break;
        default: break;
    }
}

static const char *arm_cmp_cc(IrOp op, bool is_signed) {
    switch (op) {
        case IR_CMP_EQ: return "eq";
        case IR_CMP_NE: return "ne";
        case IR_CMP_LT: return is_signed ? "lt" : "lo";
        case IR_CMP_LE: return is_signed ? "le" : "ls";
        case IR_CMP_GT: return is_signed ? "gt" : "hi";
        case IR_CMP_GE: return is_signed ? "ge" : "hs";
        default:        return "eq";
    }
}

static void emit_string_pool(StrBuf *out, const IrModule *mod) {
    if (mod->string_count == 0) return;
    strbuf_push_cstr(out, ".section .rodata\n");
    for (uint32_t i = 0; i < mod->string_count; i++) {
        const IrString *s = &mod->strings[i];
        if (s->data.len >= 8u) strbuf_push_cstr(out, ".p2align 3\n");
        strbuf_push_fmt(out, "cz_str_%u:", s->id);
        size_t total = s->data.len + 1u;
        for (size_t b = 0; b < total; b++) {
            if (b % 16u == 0u) strbuf_push_cstr(out, b == 0u ? " .byte " : "\n    .byte ");
            else               strbuf_push_cstr(out, ", ");
            unsigned byte = (b < s->data.len) ? (unsigned)(unsigned char)s->data.data[b] : 0u;
            strbuf_push_fmt(out, "%u", byte);
        }
        strbuf_push_char(out, '\n');
    }
    strbuf_push_char(out, '\n');
}

/* Minimal zero-CRT Linux AArch64 string interpolation runtime (AAPCS64). */
static void emit_fmt_runtime_arm64(StrBuf *out) {
    strbuf_push_cstr(out, ".bss\n.p2align 3\ncz_fmt_buf: .space 16384\ncz_fmt_pos: .space 8\n\n");
    strbuf_push_cstr(out, ".section .rodata\n");
    strbuf_push_cstr(out, "cz_rt_true: .byte 116, 114, 117, 101\n");
    strbuf_push_cstr(out, "cz_rt_false: .byte 102, 97, 108, 115, 101\n\n");
    strbuf_push_cstr(out, ".text\n\n");

    strbuf_push_cstr(out, "cz_rt_fmt_begin:\n");
    emit_sym_addr(out, "x10", "cz_fmt_pos");
    strbuf_push_cstr(out, "    ldr x9, [x10]\n");
    strbuf_push_cstr(out, "    cmp x9, #12288\n    b.ls cz_fmt_beg_ok\n    mov x9, xzr\n    str xzr, [x10]\n");
    strbuf_push_cstr(out, "cz_fmt_beg_ok:\n");
    emit_sym_addr(out, "x11", "cz_fmt_buf");
    strbuf_push_cstr(out, "    add x0, x11, x9\n    ret\n\n");

    /* cz_rt_fmt_append_str(x0 = ptr, x1 = len) -> x0 = copied */
    strbuf_push_cstr(out, "cz_rt_fmt_append_str:\n");
    emit_sym_addr(out, "x11", "cz_fmt_buf");
    emit_sym_addr(out, "x10", "cz_fmt_pos");
    strbuf_push_cstr(out, "    ldr x9, [x10]\n    mov x12, xzr\n    mov x13, #16383\n");
    strbuf_push_cstr(out, "cz_fmt_cp_loop:\n");
    strbuf_push_cstr(out, "    cbz x1, cz_fmt_cp_done\n");
    strbuf_push_cstr(out, "    cmp x9, x13\n    b.hs cz_fmt_cp_done\n");
    strbuf_push_cstr(out, "    ldrb w14, [x0], #1\n");
    strbuf_push_cstr(out, "    strb w14, [x11, x9]\n");
    strbuf_push_cstr(out, "    add x9, x9, #1\n    add x12, x12, #1\n    sub x1, x1, #1\n    b cz_fmt_cp_loop\n");
    strbuf_push_cstr(out, "cz_fmt_cp_done:\n");
    strbuf_push_cstr(out, "    str x9, [x10]\n    mov x0, x12\n    ret\n\n");

    /* cz_rt_fmt_append_int(x0 = val, x1 = mode [0=u64, 1=i64, 2=bool]) -> x0 = copied */
    strbuf_push_cstr(out, "cz_rt_fmt_append_int:\n");
    strbuf_push_cstr(out, "    cmp x1, #2\n    b.ne cz_fmt_num\n");
    strbuf_push_cstr(out, "    cbz x0, cz_fmt_bool_f\n");
    emit_sym_addr(out, "x0", "cz_rt_true");
    strbuf_push_cstr(out, "    mov x1, #4\n    b cz_rt_fmt_append_str\n");
    strbuf_push_cstr(out, "cz_fmt_bool_f:\n");
    emit_sym_addr(out, "x0", "cz_rt_false");
    strbuf_push_cstr(out, "    mov x1, #5\n    b cz_rt_fmt_append_str\n");
    strbuf_push_cstr(out, "cz_fmt_num:\n");
    strbuf_push_cstr(out, "    sub sp, sp, #48\n    mov x15, xzr\n");
    strbuf_push_cstr(out, "    cmp x1, #1\n    b.ne cz_fmt_unsigned\n");
    strbuf_push_cstr(out, "    cmp x0, #0\n    b.ge cz_fmt_unsigned\n");
    strbuf_push_cstr(out, "    mov x15, #1\n    neg x0, x0\n");
    strbuf_push_cstr(out, "cz_fmt_unsigned:\n");
    strbuf_push_cstr(out, "    add x9, sp, #32\n    mov x10, #10\n");
    strbuf_push_cstr(out, "    cbnz x0, cz_fmt_dig_loop\n");
    strbuf_push_cstr(out, "    mov w11, #48\n    strb w11, [x9, #-1]!\n    b cz_fmt_sign\n");
    strbuf_push_cstr(out, "cz_fmt_dig_loop:\n");
    strbuf_push_cstr(out, "    cbz x0, cz_fmt_sign\n");
    strbuf_push_cstr(out, "    udiv x11, x0, x10\n    msub x12, x11, x10, x0\n");
    strbuf_push_cstr(out, "    add w12, w12, #48\n    strb w12, [x9, #-1]!\n    mov x0, x11\n    b cz_fmt_dig_loop\n");
    strbuf_push_cstr(out, "cz_fmt_sign:\n");
    strbuf_push_cstr(out, "    cbz x15, cz_fmt_emit_num\n");
    strbuf_push_cstr(out, "    mov w11, #45\n    strb w11, [x9, #-1]!\n");
    strbuf_push_cstr(out, "cz_fmt_emit_num:\n");
    strbuf_push_cstr(out, "    str x30, [sp, #40]\n");
    strbuf_push_cstr(out, "    mov x0, x9\n    add x1, sp, #32\n    sub x1, x1, x9\n");
    strbuf_push_cstr(out, "    bl cz_rt_fmt_append_str\n");
    strbuf_push_cstr(out, "    ldr x30, [sp, #40]\n    add sp, sp, #48\n    ret\n\n");

    strbuf_push_cstr(out, "cz_rt_fmt_finish:\n");
    emit_sym_addr(out, "x11", "cz_fmt_buf");
    emit_sym_addr(out, "x10", "cz_fmt_pos");
    strbuf_push_cstr(out, "    ldr x9, [x10]\n    mov x13, #16383\n");
    strbuf_push_cstr(out, "    cmp x9, x13\n    b.hi cz_fmt_fin_done\n");
    strbuf_push_cstr(out, "    strb wzr, [x11, x9]\n    add x9, x9, #1\n    str x9, [x10]\n");
    strbuf_push_cstr(out, "cz_fmt_fin_done:\n    ret\n\n");
}

typedef struct ArmArgLoc {
    bool is_fp;
    bool on_stack;
    uint32_t idx;
} ArmArgLoc;

static uint32_t classify_arm64_args(const IrFunc *fn, const IrInstr *ins, ArmArgLoc *locs) {
    uint32_t gpr = 0u, fp = 0u, stk = 0u;
    for (uint32_t i = 0; i < ins->arg_count; i++) {
        const Type *ty = fn->slots[ins->args[i]].type;
        if (!type_needs_indirect_abi(ty) && type_is_float(ty)) {
            if (fp < 8u) { locs[i].is_fp = true;  locs[i].on_stack = false; locs[i].idx = fp++; }
            else         { locs[i].is_fp = true;  locs[i].on_stack = true;  locs[i].idx = stk++; }
        } else {
            if (gpr < 8u) { locs[i].is_fp = false; locs[i].on_stack = false; locs[i].idx = gpr++; }
            else          { locs[i].is_fp = false; locs[i].on_stack = true;  locs[i].idx = stk++; }
        }
    }
    return stk;
}

static bool emit_arm64_function(StrBuf *out, const IrModule *mod, uint32_t fn_idx, int opt_level) {
    const IrFunc *fn = &mod->funcs[fn_idx];
    bool has_sret = type_needs_indirect_abi(fn->ret_type);

    RegAllocResult ra;
    memset(&ra, 0, sizeof(ra));
    if (opt_level >= 1) {
        if (!regalloc_linear_scan_n(fn, CZ_REGALLOC_ARM64_REGS, &ra)) return false;
    }

    size_t *offsets = (size_t *)calloc(fn->slot_count ? fn->slot_count : 1u, sizeof(size_t));
    if (!offsets) { regalloc_destroy(&ra); return false; }

    size_t save_offs[CZ_REGALLOC_ARM64_REGS];
    memset(save_offs, 0, sizeof(save_offs));
    size_t local_bytes = 0u;
    for (uint32_t r = 0; r < CZ_REGALLOC_ARM64_REGS; r++) {
        if (ra.used_reg[r]) {
            local_bytes += 8u;
            save_offs[r] = local_bytes;
        }
    }
    size_t sret_off = 0u;
    if (has_sret) {
        local_bytes = align_up(local_bytes, 8u) + 8u;
        sret_off = local_bytes;
    }
    for (uint32_t i = 0; i < fn->slot_count; i++) {
        uint32_t sz = type_slot_size(fn->slots[i].type);
        uint32_t al = type_slot_align(fn->slots[i].type);
        local_bytes = align_up(local_bytes, al);
        local_bytes += sz;
        offsets[i] = local_bytes;
    }

    uint32_t max_stk_args = 0u;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if ((ins->op == IR_CALL || ins->op == IR_EXTERN_CALL) && ins->arg_count > 0) {
            ArmArgLoc *tmp = (ArmArgLoc *)calloc(ins->arg_count, sizeof(ArmArgLoc));
            if (tmp) {
                uint32_t stk = classify_arm64_args(fn, ins, tmp);
                if (stk > max_stk_args) max_stk_args = stk;
                free(tmp);
            }
        }
    }
    size_t frame_size = align_up(local_bytes + align_up((size_t)max_stk_args * 8u, 16u), 16u);

    if (fn->is_event) strbuf_push_fmt(out, "cz_ev_%u:\n", fn_idx);
    else              strbuf_push_fmt(out, "cz_fn_%.*s:\n", (int)fn->name.len, fn->name.data);
    strbuf_push_cstr(out, "    stp x29, x30, [sp, #-16]!\n    mov x29, sp\n");
    if (frame_size > 0) {
        if (frame_size <= 4095u) {
            strbuf_push_fmt(out, "    sub sp, sp, #%zu\n", frame_size);
        } else {
            emit_mov_imm64(out, "x16", (uint64_t)frame_size);
            strbuf_push_cstr(out, "    sub sp, sp, x16\n");
        }
    }
    for (uint32_t r = 0; r < CZ_REGALLOC_ARM64_REGS; r++) {
        if (ra.used_reg[r]) {
            emit_store_slot(out, regalloc_arm64_name64((int8_t)r), regalloc_arm64_name32((int8_t)r), NULL, save_offs[r]);
        }
    }

    if (has_sret) emit_store_slot(out, "x8", "w8", NULL, sret_off);

    uint32_t in_gpr = 0u, in_fp = 0u, in_stk = 0u;
    for (uint32_t i = 0; i < fn->slot_count; i++) {
        const IrSlot *slot = &fn->slots[i];
        if (!slot->is_param) continue;
        size_t off = offsets[slot->id];
        if (type_needs_indirect_abi(slot->type)) {
            if (in_gpr < 8u) strbuf_push_fmt(out, "    mov x10, x%u\n", in_gpr++);
            else             strbuf_push_fmt(out, "    ldr x10, [x29, #%u]\n", 16u + 8u * (in_stk++));
            emit_addr_fp(out, "x9", off);
            emit_copy_mem(out, "x9", "x10", type_slot_size(slot->type));
        } else if (type_is_float(slot->type)) {
            if (in_fp < 8u) {
                emit_store_fp(out, in_fp++, slot->type, off);
            } else {
                strbuf_push_fmt(out, "    ldr x9, [x29, #%u]\n", 16u + 8u * (in_stk++));
                emit_store_slot(out, "x9", "w9", slot->type, off);
            }
        } else {
            if (in_gpr < 8u) {
                char r64[8], r32[8];
                uint32_t gi = in_gpr++;
                snprintf(r64, sizeof(r64), "x%u", gi);
                snprintf(r32, sizeof(r32), "w%u", gi);
                emit_store_slot(out, r64, r32, slot->type, off);
            } else {
                strbuf_push_fmt(out, "    ldr x9, [x29, #%u]\n", 16u + 8u * (in_stk++));
                emit_store_slot(out, "x9", "w9", slot->type, off);
            }
        }
    }

    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        switch (ins->op) {
            case IR_NOP: break;
            case IR_LABEL:
                strbuf_push_fmt(out, "cz_L%u_%u:\n", fn_idx, ins->label_id);
                break;
            case IR_JMP:
                strbuf_push_fmt(out, "    b cz_L%u_%u\n", fn_idx, ins->label_id);
                break;
            case IR_JMP_IF:
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                strbuf_push_fmt(out, "    cbnz x9, cz_L%u_%u\n", fn_idx, ins->label_id);
                break;
            case IR_JMP_UNLESS:
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                strbuf_push_fmt(out, "    cbz x9, cz_L%u_%u\n", fn_idx, ins->label_id);
                break;
            case IR_CONST_INT:
            case IR_CONST_BOOL:
            case IR_CONST_FLOAT: {
                int8_t dr = slot_reg(&ra, ins->dst);
                if (dr >= 0) {
                    emit_mov_imm64(out, regalloc_arm64_name64(dr), ins->imm_u64);
                } else {
                    emit_mov_imm64(out, "x9", ins->imm_u64);
                    emit_store_slot(out, "x9", "w9", ins->type, offsets[ins->dst]);
                }
                break;
            }
            case IR_CONST_NULL:
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "xzr", "wzr");
                break;
            case IR_CONST_STR: {
                const IrString *s = &mod->strings[ins->str_id];
                char lbl[32];
                snprintf(lbl, sizeof(lbl), "cz_str_%u", s->id);
                size_t dst_off = offsets[ins->dst];
                emit_sym_addr(out, "x9", lbl);
                emit_store_slot(out, "x9", "w9", NULL, dst_off);
                emit_mov_imm64(out, "x9", (uint64_t)s->data.len);
                emit_store_slot(out, "x9", "w9", NULL, dst_off - 8u);
                break;
            }
            case IR_ZERO_MEM:
                emit_addr_fp(out, "x9", offsets[ins->dst]);
                emit_zero_mem(out, "x9", (uint32_t)ins->imm_u64);
                break;
            case IR_COPY:
                if (type_is_aggregate(ins->type)) {
                    emit_addr_fp(out, "x10", offsets[ins->a]);
                    emit_addr_fp(out, "x9", offsets[ins->dst]);
                    emit_copy_mem(out, "x9", "x10", type_slot_size(ins->type));
                } else {
                    emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                    emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                }
                break;
            case IR_ADDR_OF:
                emit_addr_fp(out, "x9", offsets[ins->a]);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, NULL, "x9", "w9");
                break;
            case IR_FIELD_PTR:
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x9", "w9");
                if (ins->imm_u64 > 0) {
                    emit_mov_imm64(out, "x10", ins->imm_u64);
                    strbuf_push_cstr(out, "    add x9, x9, x10\n");
                }
                emit_store_slot_ra(out, &ra, offsets, ins->dst, NULL, "x9", "w9");
                break;
            case IR_INDEX_PTR:
                emit_load_slot_ra(out, &ra, offsets, ins->b, fn->slots[ins->b].type, "x9", "w9");
                emit_mov_imm64(out, "x11", ins->imm_u64);
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x10", "w10");
                strbuf_push_cstr(out, "    madd x9, x9, x11, x10\n");
                emit_store_slot_ra(out, &ra, offsets, ins->dst, NULL, "x9", "w9");
                break;
            case IR_FENCE:
                strbuf_push_cstr(out, "    dmb ish\n");
                break;
            case IR_TRAP:
                strbuf_push_cstr(out, "    brk #1\n");
                break;
            case IR_SIMD_DOT_F32:
            case IR_SIMD_DOT_F64:
            case IR_SIMD_BLEND_PREMUL:
                strbuf_push_cstr(out, "    brk #1\n");
                break;
            case IR_ATOMIC_LOAD:
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x10", "w10");
                strbuf_push_fmt(out, "    ldar %s, [x10]\n",
                                (ins->type && ins->type->size == 8u) ? "x9" : "w9");
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            case IR_ATOMIC_STORE:
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x10", "w10");
                emit_load_slot_ra(out, &ra, offsets, ins->b, ins->src_type, "x9", "w9");
                strbuf_push_fmt(out, "    stlr %s, [x10]\n",
                                (ins->src_type && ins->src_type->size == 8u) ? "x9" : "w9");
                break;
            case IR_ATOMIC_FAA: {
                bool is64 = (ins->type && ins->type->size == 8u);
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x10", "w10");
                emit_load_slot_ra(out, &ra, offsets, ins->b, ins->type, "x11", "w11");
                strbuf_push_fmt(out, "1:  ldaxr %s, [x10]\n    add %s, %s, %s\n    stlxr w13, %s, [x10]\n    cbnz w13, 1b\n",
                                is64 ? "x9" : "w9", is64 ? "x12" : "w12", is64 ? "x9" : "w9",
                                is64 ? "x11" : "w11", is64 ? "x12" : "w12");
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            }
            case IR_ATOMIC_CAS: {
                bool is64 = (ins->type && ins->type->size == 8u);
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x10", "w10");
                emit_load_slot_ra(out, &ra, offsets, ins->b, ins->type, "x11", "w11");
                emit_load_slot_ra(out, &ra, offsets, ins->args[0], ins->type, "x12", "w12");
                strbuf_push_fmt(out, "1:  ldaxr %s, [x10]\n    cmp %s, %s\n    b.ne 2f\n    stlxr w13, %s, [x10]\n    cbnz w13, 1b\n2:\n",
                                is64 ? "x9" : "w9", is64 ? "x9" : "w9",
                                is64 ? "x11" : "w11", is64 ? "x12" : "w12");
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            }
            case IR_LOAD:
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x10", "w10");
                if (type_is_aggregate(ins->type)) {
                    emit_addr_fp(out, "x9", offsets[ins->dst]);
                    emit_copy_mem(out, "x9", "x10", type_slot_size(ins->type));
                } else {
                    emit_load_scalar_addr(out, "x9", "w9", ins->type, "x10");
                    emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                }
                break;
            case IR_STORE:
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x10", "w10");
                if (type_is_aggregate(ins->src_type)) {
                    emit_addr_fp(out, "x9", offsets[ins->b]);
                    emit_copy_mem(out, "x10", "x9", type_slot_size(ins->src_type));
                } else {
                    emit_load_slot_ra(out, &ra, offsets, ins->b, fn->slots[ins->b].type, "x9", "w9");
                    emit_store_scalar_addr(out, "x9", "w9", ins->src_type, "x10");
                }
                break;
            case IR_STR_PTR:
                emit_load_slot(out, "x9", "w9", NULL, offsets[ins->a]);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, NULL, "x9", "w9");
                break;
            case IR_STR_LEN:
                emit_load_slot(out, "x9", "w9", NULL, offsets[ins->a] - 8u);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, NULL, "x9", "w9");
                break;
            case IR_CAST:
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                emit_narrow_x9(out, ins->type);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            case IR_ITOF:
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                if (ins->src_type && ins->src_type->is_signed) {
                    strbuf_push_cstr(out, (ins->type->kind == TY_F32) ? "    scvtf s0, x9\n" : "    scvtf d0, x9\n");
                } else {
                    strbuf_push_cstr(out, (ins->type->kind == TY_F32) ? "    ucvtf s0, x9\n" : "    ucvtf d0, x9\n");
                }
                emit_store_fp(out, 0u, ins->type, offsets[ins->dst]);
                break;
            case IR_FTOI:
                emit_load_fp(out, 0u, ins->src_type, offsets[ins->a]);
                if (ins->type && ins->type->is_signed) {
                    strbuf_push_cstr(out, (ins->src_type->kind == TY_F32) ? "    fcvtzs x9, s0\n" : "    fcvtzs x9, d0\n");
                } else {
                    strbuf_push_cstr(out, (ins->src_type->kind == TY_F32) ? "    fcvtzu x9, s0\n" : "    fcvtzu x9, d0\n");
                }
                emit_narrow_x9(out, ins->type);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            case IR_FCAST:
                emit_load_fp(out, 0u, ins->src_type, offsets[ins->a]);
                if (ins->src_type->kind == TY_F32 && ins->type->kind == TY_F64) strbuf_push_cstr(out, "    fcvt d0, s0\n");
                else if (ins->src_type->kind == TY_F64 && ins->type->kind == TY_F32) strbuf_push_cstr(out, "    fcvt s0, d0\n");
                emit_store_fp(out, 0u, ins->type, offsets[ins->dst]);
                break;
            case IR_NEG:
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                strbuf_push_cstr(out, "    neg x9, x9\n");
                emit_narrow_x9(out, ins->type);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            case IR_NOT:
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                if (ins->type && ins->type->kind == TY_BOOL) strbuf_push_cstr(out, "    eor w9, w9, #1\n");
                else { strbuf_push_cstr(out, "    mvn x9, x9\n"); emit_narrow_x9(out, ins->type); }
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR:
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                emit_load_slot_ra(out, &ra, offsets, ins->b, fn->slots[ins->b].type, "x10", "w10");
                if (ins->op == IR_ADD)      strbuf_push_cstr(out, "    add x9, x9, x10\n");
                else if (ins->op == IR_SUB) strbuf_push_cstr(out, "    sub x9, x9, x10\n");
                else if (ins->op == IR_MUL) strbuf_push_cstr(out, "    mul x9, x9, x10\n");
                else if (ins->op == IR_AND) strbuf_push_cstr(out, "    and x9, x9, x10\n");
                else if (ins->op == IR_OR)  strbuf_push_cstr(out, "    orr x9, x9, x10\n");
                else                        strbuf_push_cstr(out, "    eor x9, x9, x10\n");
                emit_narrow_x9(out, ins->type);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            case IR_DIV: case IR_MOD: {
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                emit_load_slot_ra(out, &ra, offsets, ins->b, fn->slots[ins->b].type, "x10", "w10");
                bool is_s = ins->type && ins->type->is_signed;
                strbuf_push_cstr(out, is_s ? "    sdiv x11, x9, x10\n" : "    udiv x11, x9, x10\n");
                if (ins->op == IR_MOD) strbuf_push_cstr(out, "    msub x9, x11, x10, x9\n");
                else                   strbuf_push_cstr(out, "    mov x9, x11\n");
                emit_narrow_x9(out, ins->type);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            }
            case IR_SHL: case IR_SHR:
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                emit_load_slot_ra(out, &ra, offsets, ins->b, fn->slots[ins->b].type, "x10", "w10");
                if (ins->op == IR_SHL)                      strbuf_push_cstr(out, "    lsl x9, x9, x10\n");
                else if (ins->type && ins->type->is_signed) strbuf_push_cstr(out, "    asr x9, x9, x10\n");
                else                                        strbuf_push_cstr(out, "    lsr x9, x9, x10\n");
                emit_narrow_x9(out, ins->type);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            case IR_FNEG:
                emit_load_fp(out, 0u, ins->type, offsets[ins->a]);
                strbuf_push_cstr(out, (ins->type->kind == TY_F32) ? "    fneg s0, s0\n" : "    fneg d0, d0\n");
                emit_store_fp(out, 0u, ins->type, offsets[ins->dst]);
                break;
            case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: {
                bool f32 = (ins->type->kind == TY_F32);
                emit_load_fp(out, 0u, ins->type, offsets[ins->a]);
                emit_load_fp(out, 1u, ins->type, offsets[ins->b]);
                if (ins->op == IR_FADD)      strbuf_push_cstr(out, f32 ? "    fadd s0, s0, s1\n" : "    fadd d0, d0, d1\n");
                else if (ins->op == IR_FSUB) strbuf_push_cstr(out, f32 ? "    fsub s0, s0, s1\n" : "    fsub d0, d0, d1\n");
                else if (ins->op == IR_FMUL) strbuf_push_cstr(out, f32 ? "    fmul s0, s0, s1\n" : "    fmul d0, d0, d1\n");
                else                         strbuf_push_cstr(out, f32 ? "    fdiv s0, s0, s1\n" : "    fdiv d0, d0, d1\n");
                emit_store_fp(out, 0u, ins->type, offsets[ins->dst]);
                break;
            }
            case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
            case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                emit_load_slot_ra(out, &ra, offsets, ins->a, ins->src_type, "x9", "w9");
                emit_load_slot_ra(out, &ra, offsets, ins->b, ins->src_type, "x10", "w10");
                bool is_signed = ins->src_type ? ins->src_type->is_signed : false;
                strbuf_push_fmt(out, "    cmp x9, x10\n    cset w9, %s\n", arm_cmp_cc(ins->op, is_signed));
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            }
            case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
            case IR_FCMP_LE: case IR_FCMP_GT: case IR_FCMP_GE: {
                bool f32 = (ins->src_type && ins->src_type->kind == TY_F32);
                emit_load_fp(out, 0u, ins->src_type, offsets[ins->a]);
                emit_load_fp(out, 1u, ins->src_type, offsets[ins->b]);
                strbuf_push_cstr(out, f32 ? "    fcmp s0, s1\n" : "    fcmp d0, d1\n");
                const char *cc = "eq";
                if (ins->op == IR_FCMP_NE)      cc = "ne";
                else if (ins->op == IR_FCMP_LT) cc = "mi";
                else if (ins->op == IR_FCMP_LE) cc = "ls";
                else if (ins->op == IR_FCMP_GT) cc = "gt";
                else if (ins->op == IR_FCMP_GE) cc = "ge";
                strbuf_push_fmt(out, "    cset w9, %s\n", cc);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            }
            case IR_CALL:
            case IR_CALL_IND:
            case IR_EXTERN_CALL: {
                bool call_sret = type_needs_indirect_abi(ins->type);
                ArmArgLoc *locs = ins->arg_count ? (ArmArgLoc *)calloc(ins->arg_count, sizeof(ArmArgLoc)) : NULL;
                if (locs) classify_arm64_args(fn, ins, locs);
                if (call_sret && ins->dst >= 0) {
                    emit_addr_fp(out, "x8", offsets[ins->dst]);
                }
                for (uint32_t a = 0; a < ins->arg_count; a++) {
                    const IrSlot *arg = &fn->slots[ins->args[a]];
                    size_t off = offsets[arg->id];
                    if (type_needs_indirect_abi(arg->type)) {
                        if (!locs[a].on_stack) {
                            char r64[8];
                            snprintf(r64, sizeof(r64), "x%u", locs[a].idx);
                            emit_addr_fp(out, r64, off);
                        } else {
                            emit_addr_fp(out, "x9", off);
                            strbuf_push_fmt(out, "    str x9, [sp, #%u]\n", locs[a].idx * 8u);
                        }
                    } else if (type_is_float(arg->type)) {
                        if (!locs[a].on_stack) {
                            emit_load_fp(out, locs[a].idx, arg->type, off);
                        } else {
                            emit_load_fp(out, 16u, arg->type, off);
                            strbuf_push_fmt(out, "    str %c16, [sp, #%u]\n",
                                            (arg->type->kind == TY_F32) ? 's' : 'd', locs[a].idx * 8u);
                        }
                    } else {
                        emit_load_slot_ra(out, &ra, offsets, arg->id, arg->type, "x9", "w9");
                        if (!locs[a].on_stack) strbuf_push_fmt(out, "    mov x%u, x9\n", locs[a].idx);
                        else                   strbuf_push_fmt(out, "    str x9, [sp, #%u]\n", locs[a].idx * 8u);
                    }
                }
                free(locs);
                if (ins->op == IR_CALL) {
                    const IrFunc *callee = &mod->funcs[ins->sym_index];
                    strbuf_push_fmt(out, "    bl cz_fn_%.*s\n", (int)callee->name.len, callee->name.data);
                } else if (ins->op == IR_CALL_IND) {
                    emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x16", "w16");
                    strbuf_push_cstr(out, "    blr x16\n");
                } else {
                    const IrExtern *ext = &mod->externs[ins->sym_index];
                    strbuf_push_fmt(out, "    bl %.*s\n", (int)ext->sym_name.len, ext->sym_name.data);
                }
                if (ins->dst >= 0 && !call_sret) {
                    if (type_is_float(ins->type)) emit_store_fp(out, 0u, ins->type, offsets[ins->dst]);
                    else {
                        strbuf_push_cstr(out, "    mov x9, x0\n");
                        emit_narrow_x9(out, ins->type);
                        emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                    }
                }
                break;
            }
            case IR_FMT_BEGIN: {
                size_t dst_off = offsets[ins->dst];
                strbuf_push_cstr(out, "    bl cz_rt_fmt_begin\n");
                emit_store_slot(out, "x0", "w0", NULL, dst_off);
                emit_store_slot(out, "xzr", "wzr", NULL, dst_off - 8u);
                break;
            }
            case IR_FMT_APPEND_STR: {
                size_t dst_off = offsets[ins->dst];
                size_t src_off = offsets[ins->a];
                emit_load_slot(out, "x0", "w0", NULL, src_off);
                emit_load_slot(out, "x1", "w1", NULL, src_off - 8u);
                strbuf_push_cstr(out, "    bl cz_rt_fmt_append_str\n");
                emit_load_slot(out, "x9", "w9", NULL, dst_off - 8u);
                strbuf_push_cstr(out, "    add x9, x9, x0\n");
                emit_store_slot(out, "x9", "w9", NULL, dst_off - 8u);
                break;
            }
            case IR_FMT_APPEND_INT: {
                size_t dst_off = offsets[ins->dst];
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x0", "w0");
                int mode = 0;
                if (ins->src_type && ins->src_type->kind == TY_BOOL) mode = 2;
                else if (ins->src_type && ins->src_type->is_signed)  mode = 1;
                strbuf_push_fmt(out, "    mov x1, #%d\n    bl cz_rt_fmt_append_int\n", mode);
                emit_load_slot(out, "x9", "w9", NULL, dst_off - 8u);
                strbuf_push_cstr(out, "    add x9, x9, x0\n");
                emit_store_slot(out, "x9", "w9", NULL, dst_off - 8u);
                break;
            }
            case IR_FMT_FINISH:
                strbuf_push_cstr(out, "    bl cz_rt_fmt_finish\n");
                break;
            case IR_ASM: {
                StrView r = ins->raw_asm;
                size_t p = 0;
                while (p < r.len) {
                    while (p < r.len && (r.data[p] == ' ' || r.data[p] == '\t' || r.data[p] == '\r' || r.data[p] == '\n')) p++;
                    if (p >= r.len) break;
                    size_t st = p;
                    while (p < r.len && r.data[p] != '\n' && r.data[p] != '\r') p++;
                    size_t en = p;
                    while (en > st && (r.data[en - 1u] == ' ' || r.data[en - 1u] == '\t')) en--;
                    if (en > st) {
                        strbuf_push_cstr(out, "    ");
                        strbuf_push_bytes(out, r.data + st, en - st);
                        strbuf_push_char(out, '\n');
                    }
                }
                break;
            }
            case IR_LOAD_GLOBAL:
                strbuf_push_fmt(out, "    adrp x10, cz_state_%u\n    add x10, x10, :lo12:cz_state_%u\n",
                                ins->sym_index, ins->sym_index);
                emit_load_scalar_addr(out, "x9", "w9", ins->type, "x10");
                emit_store_slot_ra(out, &ra, offsets, ins->dst, ins->type, "x9", "w9");
                break;
            case IR_STORE_GLOBAL:
                strbuf_push_fmt(out, "    adrp x10, cz_state_%u\n    add x10, x10, :lo12:cz_state_%u\n",
                                ins->sym_index, ins->sym_index);
                emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x9", "w9");
                emit_store_scalar_addr(out, "x9", "w9", ins->src_type, "x10");
                break;
            case IR_ADDR_GLOBAL:
                strbuf_push_fmt(out, "    adrp x9, cz_state_%u\n    add x9, x9, :lo12:cz_state_%u\n",
                                ins->sym_index, ins->sym_index);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, NULL, "x9", "w9");
                break;
            case IR_ADDR_FN: {
                const IrFunc *tf = &mod->funcs[ins->sym_index];
                strbuf_push_fmt(out, "    adrp x9, cz_fn_%.*s\n    add x9, x9, :lo12:cz_fn_%.*s\n",
                                (int)tf->name.len, tf->name.data, (int)tf->name.len, tf->name.data);
                emit_store_slot_ra(out, &ra, offsets, ins->dst, NULL, "x9", "w9");
                break;
            }
            case IR_UI_SET_TEXT: {
                size_t s_off = offsets[ins->a];
                emit_mov_imm64(out, "x0", ins->imm_u64);
                emit_load_slot(out, "x1", "w1", NULL, s_off);
                emit_load_slot(out, "x2", "w2", NULL, s_off - 8u);
                strbuf_push_cstr(out, "    bl cz_ui_set_text\n");
                break;
            }
            case IR_UI_GET_TEXT: {
                size_t dst_off = offsets[ins->dst];
                emit_mov_imm64(out, "x0", ins->imm_u64);
                strbuf_push_cstr(out, "    bl cz_ui_get_text\n");
                emit_store_slot(out, "x0", "w0", NULL, dst_off);
                emit_mov_imm64(out, "x0", ins->imm_u64);
                strbuf_push_cstr(out, "    bl cz_ui_get_text_len\n");
                emit_store_slot(out, "x0", "w0", NULL, dst_off - 8u);
                break;
            }
            case IR_UI_SET_VALUE:
                emit_mov_imm64(out, "x0", ins->imm_u64);
                emit_load_slot_ra(out, &ra, offsets, ins->a, NULL, "x1", "w1");
                strbuf_push_cstr(out, "    bl cz_ui_set_value\n");
                break;
            case IR_UI_GET_VALUE:
                emit_mov_imm64(out, "x0", ins->imm_u64);
                strbuf_push_cstr(out, "    bl cz_ui_get_value\n");
                emit_store_slot_ra(out, &ra, offsets, ins->dst, NULL, "x0", "w0");
                break;
            case IR_UI_MARK_DIRTY:
                emit_mov_imm64(out, "x0", ins->imm_u64);
                strbuf_push_cstr(out, "    bl cz_ui_mark_dirty\n");
                break;
            case IR_RET:
                if (ins->a >= 0) {
                    if (has_sret) {
                        emit_load_slot(out, "x9", "w9", NULL, sret_off);
                        emit_addr_fp(out, "x10", offsets[ins->a]);
                        emit_copy_mem(out, "x9", "x10", type_slot_size(fn->ret_type));
                    } else if (type_is_float(fn->ret_type)) {
                        emit_load_fp(out, 0u, fn->ret_type, offsets[ins->a]);
                    } else {
                        emit_load_slot_ra(out, &ra, offsets, ins->a, fn->slots[ins->a].type, "x0", "w0");
                    }
                }
                strbuf_push_fmt(out, "    b cz_epilogue_%u\n", fn_idx);
                break;
        }
    }

    strbuf_push_fmt(out, "cz_epilogue_%u:\n", fn_idx);
    for (uint32_t r = 0; r < CZ_REGALLOC_ARM64_REGS; r++) {
        if (ra.used_reg[r]) {
            emit_load_slot(out, regalloc_arm64_name64((int8_t)r), regalloc_arm64_name32((int8_t)r), NULL, save_offs[r]);
        }
    }
    strbuf_push_cstr(out, "    mov sp, x29\n    ldp x29, x30, [sp], #16\n    ret\n\n");
    regalloc_destroy(&ra);
    free(offsets);
    return true;
}

typedef struct ArmFlatUiNode {
    int32_t kind, parent_idx, widget_id, padding, gap, font_size, font_bold;
    uint32_t color_rgb;
    StrView text;
} ArmFlatUiNode;

static void arm_flatten_czi(const CziNode *n, int32_t parent_idx, ArmFlatUiNode **arr, size_t *count, size_t *cap) {
    ArmFlatUiNode f;
    memset(&f, 0, sizeof(f));
    if (str_eq_cstr(n->kind, "column"))        f.kind = 1;
    else if (str_eq_cstr(n->kind, "row"))      f.kind = 2;
    else if (str_eq_cstr(n->kind, "label"))    f.kind = 3;
    else if (str_eq_cstr(n->kind, "button"))   f.kind = 4;
    else if (str_eq_cstr(n->kind, "input"))    f.kind = 5;
    else if (str_eq_cstr(n->kind, "checkbox")) f.kind = 6;
    else if (str_eq_cstr(n->kind, "progress")) f.kind = 7;
    else if (str_eq_cstr(n->kind, "slider"))   f.kind = 8;
    else if (str_eq_cstr(n->kind, "textarea")) f.kind = 9;
    else if (str_eq_cstr(n->kind, "tab"))      f.kind = 10;
    else if (str_eq_cstr(n->kind, "list"))     f.kind = 11;
    else                                       f.kind = 1;
    f.parent_idx = parent_idx;
    f.widget_id = n->widget_id;
    f.color_rgb = 0xFFFFFFFFu;
    const CziProp *p;
    if ((p = czi_find_prop(n->props, n->prop_count, "padding")) && p->kind == CZI_VAL_INT) f.padding = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "gap")) && p->kind == CZI_VAL_INT) f.gap = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "size")) && p->kind == CZI_VAL_INT) f.font_size = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "value")) && p->kind == CZI_VAL_INT) f.font_size = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "weight")) && str_eq_cstr(p->str_val, "bold")) f.font_bold = 1;
    if ((p = czi_find_prop(n->props, n->prop_count, "color")) && p->kind == CZI_VAL_COLOR) f.color_rgb = p->color_rgba;
    if ((p = czi_find_prop(n->props, n->prop_count, "text")) && p->kind == CZI_VAL_STRING) f.text = p->str_val;
    if (*count == *cap) {
        size_t nc = *cap ? *cap * 2u : 16u;
        ArmFlatUiNode *grown = (ArmFlatUiNode *)realloc(*arr, nc * sizeof(ArmFlatUiNode));
        if (!grown) return;
        *arr = grown; *cap = nc;
    }
    int32_t my_idx = (int32_t)(*count);
    (*arr)[(*count)++] = f;
    for (size_t i = 0; i < n->child_count; i++) arm_flatten_czi(n->children[i], my_idx, arr, count, cap);
}

static void arm_emit_bytes_label(StrBuf *out, const char *label, StrView text) {
    strbuf_push_fmt(out, "%s:", label);
    size_t total = text.len + 1u;
    for (size_t b = 0; b < total; b++) {
        if (b % 16u == 0u) strbuf_push_cstr(out, b == 0u ? " .byte " : "\n    .byte ");
        else               strbuf_push_cstr(out, ", ");
        strbuf_push_fmt(out, "%u", (b < text.len) ? (unsigned)(unsigned char)text.data[b] : 0u);
    }
    strbuf_push_char(out, '\n');
}

static void emit_arm64_ui_descriptors(StrBuf *out, const IrModule *mod) {
    if (!mod->ui_doc || mod->ui_doc->decl_count == 0) return;
    const CziDecl *win = NULL;
    for (size_t i = 0; i < mod->ui_doc->decl_count; i++) {
        if (!mod->ui_doc->decls[i]->is_component) { win = mod->ui_doc->decls[i]; break; }
    }
    if (!win) return;
    ArmFlatUiNode *nodes = NULL;
    size_t ncount = 0, ncap = 0;
    for (size_t c = 0; c < win->child_count; c++) arm_flatten_czi(win->children[c], -1, &nodes, &ncount, &ncap);
    const CziProp *tp = czi_find_prop(win->props, win->prop_count, "title");
    const CziProp *wp = czi_find_prop(win->props, win->prop_count, "width");
    const CziProp *hp = czi_find_prop(win->props, win->prop_count, "height");
    const CziProp *th = czi_find_prop(win->props, win->prop_count, "theme");
    StrView title = (tp && tp->kind == CZI_VAL_STRING) ? tp->str_val : win->name;
    int32_t width = (wp && wp->kind == CZI_VAL_INT) ? (int32_t)wp->int_val : 400;
    int32_t height = (hp && hp->kind == CZI_VAL_INT) ? (int32_t)hp->int_val : 260;
    int32_t dark = (th && str_eq_cstr(th->str_val, "light")) ? 0 : 1;

    strbuf_push_cstr(out, ".section .rodata\n");
    arm_emit_bytes_label(out, "cz_ui_title_0", title);
    for (size_t i = 0; i < ncount; i++) {
        if (nodes[i].text.len > 0) {
            char lbl[32];
            snprintf(lbl, sizeof(lbl), "cz_ui_txt_%zu", i);
            arm_emit_bytes_label(out, lbl, nodes[i].text);
        }
    }
    strbuf_push_char(out, '\n');

    strbuf_push_cstr(out, ".data\n.p2align 3\ncz_ui_nodes_0:\n");
    for (size_t i = 0; i < ncount; i++) {
        const ArmFlatUiNode *fn = &nodes[i];
        int32_t click_idx = -1;
        if (fn->widget_id >= 0) {
            for (uint32_t fi = 0; fi < mod->func_count; fi++) {
                if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == fn->widget_id) { click_idx = (int32_t)fi; break; }
            }
        }
        strbuf_push_fmt(out, "    .long %d, %d, %d, %d, %d, %d, %d, %u\n",
                        fn->kind, fn->parent_idx, fn->widget_id, fn->padding,
                        fn->gap, fn->font_size, fn->font_bold, fn->color_rgb);
        if (fn->text.len > 0) strbuf_push_fmt(out, "    .quad cz_ui_txt_%zu\n", i);
        else                  strbuf_push_cstr(out, "    .quad 0\n");
        if (click_idx >= 0)   strbuf_push_fmt(out, "    .quad cz_ev_%d\n", click_idx);
        else                  strbuf_push_cstr(out, "    .quad 0\n");
    }
    int32_t load_idx = -1;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == -1) { load_idx = (int32_t)fi; break; }
    }
    strbuf_push_cstr(out, "cz_ui_win_0:\n    .quad cz_ui_title_0\n");
    strbuf_push_fmt(out, "    .long %d, %d, %d, 0\n", width, height, dark);
    if (load_idx >= 0) strbuf_push_fmt(out, "    .quad cz_ev_%d\n", load_idx);
    else               strbuf_push_cstr(out, "    .quad 0\n");
    if (ncount > 0)    strbuf_push_cstr(out, "    .quad cz_ui_nodes_0\n");
    else               strbuf_push_cstr(out, "    .quad 0\n");
    strbuf_push_fmt(out, "    .long %zu, 0\n\n", ncount);
    free(nodes);
}

bool emit_arm64(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags) {
    (void)diags;
    if (!mod || !out_asm) return false;
    int opt_level = opts ? opts->opt_level : 1;

    strbuf_push_cstr(out_asm, "// Generated by Cz-lang v2.0 (linux-arm64, AAPCS64, ELF64, zero-CRT)\n\n");
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        const IrExtern *ex = &mod->externs[i];
        if (str_eq_cstr(ex->sym_name, "ExitProcess")) continue;
        strbuf_push_fmt(out_asm, ".extern %.*s\n", (int)ex->sym_name.len, ex->sym_name.data);
    }
    if (mod->ui_doc != NULL) {
        strbuf_push_cstr(out_asm, ".extern cz_ui_run\n.extern cz_ui_set_text\n.extern cz_ui_get_text\n.extern cz_ui_get_text_len\n.extern cz_ui_set_value\n.extern cz_ui_get_value\n.extern cz_ui_set_timer\n.extern cz_ui_mark_dirty\n");
    }
    strbuf_push_char(out_asm, '\n');

    emit_string_pool(out_asm, mod);
    if (mod->global_count > 0) {
        strbuf_push_cstr(out_asm, ".data\n.p2align 3\n");
        for (uint32_t g = 0; g < mod->global_count; g++) {
            strbuf_push_fmt(out_asm, "cz_state_%u: .quad %llu\n", mod->globals[g].id,
                            (unsigned long long)mod->globals[g].init_u64);
        }
        strbuf_push_char(out_asm, '\n');
    }
    if (mod->ui_doc != NULL) emit_arm64_ui_descriptors(out_asm, mod);
    if (mod->needs_fmt_rt) emit_fmt_runtime_arm64(out_asm);
    else                   strbuf_push_cstr(out_asm, ".text\n\n");

    for (uint32_t i = 0; i < mod->func_count; i++) {
        if (!emit_arm64_function(out_asm, mod, i, opt_level)) return false;
    }

    if (mod->ui_doc != NULL) {
        strbuf_push_cstr(out_asm, ".globl _start\n_start:\n");
        strbuf_push_cstr(out_asm, "    mov x29, xzr\n    mov x9, sp\n    and x9, x9, #-16\n    mov sp, x9\n");
        for (uint32_t fi = 0; fi < mod->func_count; fi++) {
            if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == -2) {
                int32_t tick_ms = 250;
                for (size_t wi = 0; wi < mod->ui_doc->decl_count; wi++) {
                    if (!mod->ui_doc->decls[wi]->is_component) {
                        const CziProp *tp = czi_find_prop(mod->ui_doc->decls[wi]->props, mod->ui_doc->decls[wi]->prop_count, "tick");
                        if (tp && tp->int_val >= 16) tick_ms = (int32_t)tp->int_val;
                        break;
                    }
                }
                char evn[32]; snprintf(evn, sizeof(evn), "cz_ev_%u", fi);
                emit_sym_addr(out_asm, "x0", evn);
                strbuf_push_fmt(out_asm, "    mov x1, #%d\n    bl cz_ui_set_timer\n", tick_ms);
                break;
            }
        }
        emit_sym_addr(out_asm, "x0", "cz_ui_win_0");
        strbuf_push_cstr(out_asm, "    bl cz_ui_run\n    mov x8, #93\n    svc #0\n    brk #0\n");
    } else if (mod->main_func_index >= 0) {
        const IrFunc *main_fn = &mod->funcs[mod->main_func_index];
        strbuf_push_cstr(out_asm, ".globl _start\n_start:\n");
        strbuf_push_cstr(out_asm, "    mov x29, xzr\n");
        strbuf_push_cstr(out_asm, "    mov x9, sp\n    and x9, x9, #-16\n    mov sp, x9\n");
        strbuf_push_fmt(out_asm, "    bl cz_fn_%.*s\n", (int)main_fn->name.len, main_fn->name.data);
        if (!main_fn->ret_type || main_fn->ret_type->kind == TY_VOID) {
            strbuf_push_cstr(out_asm, "    mov x0, xzr\n");
        }
        /* Direct Linux AArch64 SYS_exit (93) — zero libc dependency. */
        strbuf_push_cstr(out_asm, "    mov x8, #93\n    svc #0\n    brk #0\n");
    }
    return true;
}
