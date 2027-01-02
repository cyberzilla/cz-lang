#include "backend.h"
#include "../common/ui_theme.h"
#include "regalloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Win64Dialect {
    bool is_masm;
    const char *qword_ptr;
    const char *dword_ptr;
    const char *word_ptr;
    const char *byte_ptr;
} Win64Dialect;

static Win64Dialect get_dialect(AsmDialect d) {
    Win64Dialect w;
    w.is_masm = (d == ASM_DIALECT_MASM);
    if (w.is_masm) {
        w.qword_ptr = "qword ptr";
        w.dword_ptr = "dword ptr";
        w.word_ptr  = "word ptr";
        w.byte_ptr  = "byte ptr";
    } else {
        w.qword_ptr = "qword";
        w.dword_ptr = "dword";
        w.word_ptr  = "word";
        w.byte_ptr  = "byte";
    }
    return w;
}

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

static const char *arg_reg(uint32_t index) {
    switch (index) {
        case 0: return "rcx";
        case 1: return "rdx";
        case 2: return "r8";
        case 3: return "r9";
        default: return NULL;
    }
}

static const char *arg_reg_32(uint32_t index) {
    switch (index) {
        case 0: return "ecx";
        case 1: return "edx";
        case 2: return "r8d";
        case 3: return "r9d";
        default: return NULL;
    }
}

static const char *arg_reg_16(uint32_t index) {
    switch (index) {
        case 0: return "cx";
        case 1: return "dx";
        case 2: return "r8w";
        case 3: return "r9w";
        default: return NULL;
    }
}

static const char *arg_reg_8(uint32_t index) {
    switch (index) {
        case 0: return "cl";
        case 1: return "dl";
        case 2: return "r8b";
        case 3: return "r9b";
        default: return NULL;
    }
}

static const char *arg_xmm(uint32_t index) {
    switch (index) {
        case 0: return "xmm0";
        case 1: return "xmm1";
        case 2: return "xmm2";
        case 3: return "xmm3";
        default: return NULL;
    }
}

static void emit_copy_mem(
    StrBuf *out,
    const Win64Dialect *d,
    const char *dst_reg,
    const char *src_reg,
    uint32_t size
) {
    /* Uses r10/r10d/r10w/r10b as scratch without clobbering rax/rcx/rdx/rsi/rdi. */
    uint32_t off = 0;
    while (off + 8u <= size) {
        strbuf_push_fmt(out, "    mov r10, %s [%s + %u]\n", d->qword_ptr, src_reg, off);
        strbuf_push_fmt(out, "    mov %s [%s + %u], r10\n", d->qword_ptr, dst_reg, off);
        off += 8u;
    }
    if (off + 4u <= size) {
        strbuf_push_fmt(out, "    mov r10d, %s [%s + %u]\n", d->dword_ptr, src_reg, off);
        strbuf_push_fmt(out, "    mov %s [%s + %u], r10d\n", d->dword_ptr, dst_reg, off);
        off += 4u;
    }
    if (off + 2u <= size) {
        strbuf_push_fmt(out, "    mov r10w, %s [%s + %u]\n", d->word_ptr, src_reg, off);
        strbuf_push_fmt(out, "    mov %s [%s + %u], r10w\n", d->word_ptr, dst_reg, off);
        off += 2u;
    }
    if (off + 1u <= size) {
        strbuf_push_fmt(out, "    mov r10b, %s [%s + %u]\n", d->byte_ptr, src_reg, off);
        strbuf_push_fmt(out, "    mov %s [%s + %u], r10b\n", d->byte_ptr, dst_reg, off);
    }
}

static void emit_zero_mem(StrBuf *out, const Win64Dialect *d, const char *dst_reg, uint32_t size) {
    strbuf_push_cstr(out, "    xor r10d, r10d\n");
    uint32_t off = 0;
    while (off + 8u <= size) {
        strbuf_push_fmt(out, "    mov %s [%s + %u], r10\n", d->qword_ptr, dst_reg, off);
        off += 8u;
    }
    if (off + 4u <= size) {
        strbuf_push_fmt(out, "    mov %s [%s + %u], r10d\n", d->dword_ptr, dst_reg, off);
        off += 4u;
    }
    if (off + 2u <= size) {
        strbuf_push_fmt(out, "    mov %s [%s + %u], r10w\n", d->word_ptr, dst_reg, off);
        off += 2u;
    }
    if (off + 1u <= size) {
        strbuf_push_fmt(out, "    mov %s [%s + %u], r10b\n", d->byte_ptr, dst_reg, off);
    }
}

static void emit_load_scalar_addr(StrBuf *out, const Win64Dialect *d, const char *reg64, const Type *t, const char *addr) {
    uint32_t sz = type_slot_size(t);
    bool is_signed = t && !type_is_float(t) ? t->is_signed : false;
    const char *reg32 = (strcmp(reg64, "rcx") == 0) ? "ecx" : "eax";
    if (sz == 1u) {
        if (is_signed) strbuf_push_fmt(out, "    movsx %s, %s [%s]\n", reg64, d->byte_ptr, addr);
        else           strbuf_push_fmt(out, "    movzx %s, %s [%s]\n", reg64, d->byte_ptr, addr);
    } else if (sz == 2u) {
        if (is_signed) strbuf_push_fmt(out, "    movsx %s, %s [%s]\n", reg64, d->word_ptr, addr);
        else           strbuf_push_fmt(out, "    movzx %s, %s [%s]\n", reg64, d->word_ptr, addr);
    } else if (sz == 4u) {
        if (is_signed) strbuf_push_fmt(out, "    movsxd %s, %s [%s]\n", reg64, d->dword_ptr, addr);
        else           strbuf_push_fmt(out, "    mov %s, %s [%s]\n", reg32, d->dword_ptr, addr);
    } else {
        strbuf_push_fmt(out, "    mov %s, %s [%s]\n", reg64, d->qword_ptr, addr);
    }
}

static void emit_store_rax_addr(StrBuf *out, const Win64Dialect *d, const Type *t, const char *addr) {
    uint32_t sz = type_slot_size(t);
    if (sz == 1u)      strbuf_push_fmt(out, "    mov %s [%s], al\n", d->byte_ptr, addr);
    else if (sz == 2u) strbuf_push_fmt(out, "    mov %s [%s], ax\n", d->word_ptr, addr);
    else if (sz == 4u) strbuf_push_fmt(out, "    mov %s [%s], eax\n", d->dword_ptr, addr);
    else               strbuf_push_fmt(out, "    mov %s [%s], rax\n", d->qword_ptr, addr);
}

static void emit_load_reg(StrBuf *out, const Win64Dialect *d, const char *reg64, const Type *t, size_t off) {
    char addr[64];
    snprintf(addr, sizeof(addr), "rbp - %zu", off);
    emit_load_scalar_addr(out, d, reg64, t, addr);
}

static void emit_store_rax(StrBuf *out, const Win64Dialect *d, const Type *t, size_t off) {
    char addr[64];
    snprintf(addr, sizeof(addr), "rbp - %zu", off);
    emit_store_rax_addr(out, d, t, addr);
}

static void emit_load_xmm(StrBuf *out, const Win64Dialect *d, const char *xmm, const Type *t, size_t off) {
    if (t && t->kind == TY_F32) {
        strbuf_push_fmt(out, "    movss %s, %s [rbp - %zu]\n", xmm, d->dword_ptr, off);
    } else {
        strbuf_push_fmt(out, "    movsd %s, %s [rbp - %zu]\n", xmm, d->qword_ptr, off);
    }
}

static void emit_store_xmm(StrBuf *out, const Win64Dialect *d, const char *xmm, const Type *t, size_t off) {
    if (t && t->kind == TY_F32) {
        strbuf_push_fmt(out, "    movss %s [rbp - %zu], %s\n", d->dword_ptr, off, xmm);
    } else {
        strbuf_push_fmt(out, "    movsd %s [rbp - %zu], %s\n", d->qword_ptr, off, xmm);
    }
}

static void emit_narrow_rax(StrBuf *out, const Type *t) {
    if (!t || type_is_aggregate(t) || type_is_float(t)) return;
    switch (t->kind) {
        case TY_BOOL:
            strbuf_push_cstr(out, "    test rax, rax\n");
            strbuf_push_cstr(out, "    setne al\n");
            strbuf_push_cstr(out, "    movzx eax, al\n");
            break;
        case TY_I8:  strbuf_push_cstr(out, "    movsx rax, al\n"); break;
        case TY_U8:  strbuf_push_cstr(out, "    movzx eax, al\n"); break;
        case TY_I16: strbuf_push_cstr(out, "    movsx rax, ax\n"); break;
        case TY_U16: strbuf_push_cstr(out, "    movzx eax, ax\n"); break;
        case TY_I32: strbuf_push_cstr(out, "    movsxd rax, eax\n"); break;
        case TY_U32: strbuf_push_cstr(out, "    mov eax, eax\n"); break;
        default: break;
    }
}

static void emit_lea_str_label(StrBuf *out, const Win64Dialect *d, const char *reg64, uint32_t str_id) {
    if (d->is_masm) strbuf_push_fmt(out, "    lea %s, cz_str_%u\n", reg64, str_id);
    else            strbuf_push_fmt(out, "    lea %s, [rel cz_str_%u]\n", reg64, str_id);
}

static const char *cmp_cc(IrOp op, bool is_signed) {
    switch (op) {
        case IR_CMP_EQ: return "e";
        case IR_CMP_NE: return "ne";
        case IR_CMP_LT: return is_signed ? "l"  : "b";
        case IR_CMP_LE: return is_signed ? "le" : "be";
        case IR_CMP_GT: return is_signed ? "g"  : "a";
        case IR_CMP_GE: return is_signed ? "ge" : "ae";
        default:        return "e";
    }
}

static void emit_string_pool(StrBuf *out, const IrModule *mod, const Win64Dialect *d) {
    if (mod->string_count == 0) return;
    strbuf_push_cstr(out, d->is_masm ? ".const\n" : "section .rdata\n");
    for (uint32_t i = 0; i < mod->string_count; i++) {
        const IrString *s = &mod->strings[i];
        strbuf_push_fmt(out, "cz_str_%u", s->id);
        size_t total = s->data.len + 1u;
        for (size_t b = 0; b < total; b++) {
            if (b % 16u == 0u) strbuf_push_cstr(out, b == 0u ? " db " : "\n    db ");
            else               strbuf_push_cstr(out, ", ");
            unsigned byte = (b < s->data.len) ? (unsigned)(unsigned char)s->data.data[b] : 0u;
            strbuf_push_fmt(out, "%u", byte);
        }
        strbuf_push_char(out, '\n');
    }
    strbuf_push_char(out, '\n');
}

static void emit_load_slot(
    StrBuf *out,
    const Win64Dialect *d,
    const char *reg64,
    const IrFunc *fn,
    const size_t *offsets,
    const RegAllocResult *ra,
    int32_t slot_id
) {
    const Type *t = fn->slots[slot_id].type;
    int8_t preg = (ra && ra->slot_reg) ? ra->slot_reg[slot_id] : -1;
    if (preg >= 0) {
        const char *p64 = regalloc_phys_name64(preg);
        if (strcmp(reg64, p64) != 0) {
            strbuf_push_fmt(out, "    mov %s, %s\n", reg64, p64);
        }
        return;
    }
    emit_load_reg(out, d, reg64, t, offsets[slot_id]);
}

static void emit_store_slot_rax(
    StrBuf *out,
    const Win64Dialect *d,
    const IrFunc *fn,
    const size_t *offsets,
    const RegAllocResult *ra,
    int32_t slot_id
) {
    const Type *t = fn->slots[slot_id].type;
    int8_t preg = (ra && ra->slot_reg) ? ra->slot_reg[slot_id] : -1;
    if (preg >= 0) {
        strbuf_push_fmt(out, "    mov %s, rax\n", regalloc_phys_name64(preg));
        return;
    }
    emit_store_rax(out, d, t, offsets[slot_id]);
}

static void emit_call_args(
    StrBuf *out,
    const Win64Dialect *d,
    const IrFunc *fn,
    const size_t *offsets,
    const RegAllocResult *ra,
    const IrInstr *ins,
    bool has_sret
) {
    uint32_t shift = has_sret ? 1u : 0u;
    if (has_sret && ins->dst >= 0) {
        strbuf_push_fmt(out, "    lea rcx, [rbp - %zu]\n", offsets[ins->dst]);
    }
    for (uint32_t i = 0; i < ins->arg_count; i++) {
        uint32_t abi_idx = i + shift;
        const IrSlot *arg = &fn->slots[ins->args[i]];
        size_t off = offsets[arg->id];
        if (type_needs_indirect_abi(arg->type)) {
            if (abi_idx < 4u) {
                strbuf_push_fmt(out, "    lea %s, [rbp - %zu]\n", arg_reg(abi_idx), off);
            } else {
                strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", off);
                strbuf_push_fmt(out, "    mov %s [rsp + %u], rax\n", d->qword_ptr, abi_idx * 8u);
            }
        } else if (type_is_float(arg->type)) {
            if (abi_idx < 4u) {
                emit_load_xmm(out, d, arg_xmm(abi_idx), arg->type, off);
            } else {
                emit_load_xmm(out, d, "xmm0", arg->type, off);
                if (arg->type->kind == TY_F32) {
                    strbuf_push_fmt(out, "    movss %s [rsp + %u], xmm0\n", d->dword_ptr, abi_idx * 8u);
                } else {
                    strbuf_push_fmt(out, "    movsd %s [rsp + %u], xmm0\n", d->qword_ptr, abi_idx * 8u);
                }
            }
        } else {
            emit_load_slot(out, d, "rax", fn, offsets, ra, arg->id);
            if (abi_idx < 4u) {
                strbuf_push_fmt(out, "    mov %s, rax\n", arg_reg(abi_idx));
            } else {
                strbuf_push_fmt(out, "    mov %s [rsp + %u], rax\n", d->qword_ptr, abi_idx * 8u);
            }
        }
    }
}

static void emit_fmt_runtime(StrBuf *out, const Win64Dialect *d) {
    const char *lea_buf = d->is_masm ? "lea r8, cz_fmt_buf\n" : "lea r8, [rel cz_fmt_buf]\n";
    const char *mov_pos_r9 = d->is_masm ? "mov r9, qword ptr [cz_fmt_pos]\n" : "mov r9, qword [rel cz_fmt_pos]\n";
    const char *str_pos_r9 = d->is_masm ? "mov qword ptr [cz_fmt_pos], r9\n" : "mov qword [rel cz_fmt_pos], r9\n";
    const char *str_pos_0  = d->is_masm ? "mov qword ptr [cz_fmt_pos], 0\n" : "mov qword [rel cz_fmt_pos], 0\n";
    const char *byte_p = d->byte_ptr;

    if (d->is_masm) {
        strbuf_push_cstr(out, ".data?\n");
        strbuf_push_cstr(out, "cz_fmt_buf db 16384 dup(?)\n");
        strbuf_push_cstr(out, "cz_fmt_pos dq ?\n\n");
        strbuf_push_cstr(out, ".const\n");
    } else {
        strbuf_push_cstr(out, "section .bss\n");
        strbuf_push_cstr(out, "cz_fmt_buf resb 16384\n");
        strbuf_push_cstr(out, "cz_fmt_pos resq 1\n\n");
        strbuf_push_cstr(out, "section .rdata\n");
    }
    strbuf_push_cstr(out, "cz_rt_true db 116, 114, 117, 101\n");
    strbuf_push_cstr(out, "cz_rt_false db 102, 97, 108, 115, 101\n\n");

    strbuf_push_cstr(out, d->is_masm ? ".code\n\n" : "section .text\n\n");

    /* cz_rt_fmt_begin() -> rax = &cz_fmt_buf[pos] */
    strbuf_push_cstr(out, d->is_masm ? "cz_rt_fmt_begin proc\n" : "cz_rt_fmt_begin:\n");
    strbuf_push_fmt(out, "    %s", mov_pos_r9);
    strbuf_push_cstr(out, "    cmp r9, 12288\n");
    strbuf_push_cstr(out, "    jbe cz_fmt_beg_ok\n");
    strbuf_push_cstr(out, "    xor r9d, r9d\n");
    strbuf_push_fmt(out, "    %s", str_pos_0);
    strbuf_push_cstr(out, "cz_fmt_beg_ok:\n");
    strbuf_push_fmt(out, "    %s", lea_buf);
    strbuf_push_cstr(out, "    lea rax, [r8 + r9]\n");
    strbuf_push_cstr(out, "    ret\n");
    if (d->is_masm) strbuf_push_cstr(out, "cz_rt_fmt_begin endp\n");
    strbuf_push_char(out, '\n');

    /* cz_rt_fmt_append_str(rcx = ptr, rdx = len) -> rax = copied */
    strbuf_push_cstr(out, d->is_masm ? "cz_rt_fmt_append_str proc\n" : "cz_rt_fmt_append_str:\n");
    strbuf_push_fmt(out, "    %s", lea_buf);
    strbuf_push_fmt(out, "    %s", mov_pos_r9);
    strbuf_push_cstr(out, "    xor eax, eax\n");
    strbuf_push_cstr(out, "cz_fmt_cp_loop:\n");
    strbuf_push_cstr(out, "    test rdx, rdx\n");
    strbuf_push_cstr(out, "    jz cz_fmt_cp_done\n");
    strbuf_push_cstr(out, "    cmp r9, 16383\n");
    strbuf_push_cstr(out, "    jae cz_fmt_cp_done\n");
    strbuf_push_fmt(out, "    mov r10b, %s [rcx]\n", byte_p);
    strbuf_push_fmt(out, "    mov %s [r8 + r9], r10b\n", byte_p);
    strbuf_push_cstr(out, "    inc rcx\n");
    strbuf_push_cstr(out, "    inc r9\n");
    strbuf_push_cstr(out, "    inc rax\n");
    strbuf_push_cstr(out, "    dec rdx\n");
    strbuf_push_cstr(out, "    jmp cz_fmt_cp_loop\n");
    strbuf_push_cstr(out, "cz_fmt_cp_done:\n");
    strbuf_push_fmt(out, "    %s", str_pos_r9);
    strbuf_push_cstr(out, "    ret\n");
    if (d->is_masm) strbuf_push_cstr(out, "cz_rt_fmt_append_str endp\n");
    strbuf_push_char(out, '\n');

    /* cz_rt_fmt_append_int(rcx = value, rdx = mode [0=u64, 1=i64, 2=bool]) -> rax = copied */
    strbuf_push_cstr(out, d->is_masm ? "cz_rt_fmt_append_int proc\n" : "cz_rt_fmt_append_int:\n");
    strbuf_push_cstr(out, "    cmp rdx, 2\n");
    strbuf_push_cstr(out, "    jne cz_fmt_num\n");
    strbuf_push_cstr(out, "    test rcx, rcx\n");
    strbuf_push_cstr(out, "    jz cz_fmt_bool_f\n");
    strbuf_push_cstr(out, d->is_masm ? "    lea rcx, cz_rt_true\n" : "    lea rcx, [rel cz_rt_true]\n");
    strbuf_push_cstr(out, "    mov edx, 4\n");
    strbuf_push_cstr(out, "    jmp cz_rt_fmt_append_str\n");
    strbuf_push_cstr(out, "cz_fmt_bool_f:\n");
    strbuf_push_cstr(out, d->is_masm ? "    lea rcx, cz_rt_false\n" : "    lea rcx, [rel cz_rt_false]\n");
    strbuf_push_cstr(out, "    mov edx, 5\n");
    strbuf_push_cstr(out, "    jmp cz_rt_fmt_append_str\n");
    strbuf_push_cstr(out, "cz_fmt_num:\n");
    strbuf_push_cstr(out, "    sub rsp, 40\n");
    strbuf_push_cstr(out, "    xor r11d, r11d\n"); /* r11 = is_neg */
    strbuf_push_cstr(out, "    cmp rdx, 1\n");
    strbuf_push_cstr(out, "    jne cz_fmt_unsigned\n");
    strbuf_push_cstr(out, "    test rcx, rcx\n");
    strbuf_push_cstr(out, "    jns cz_fmt_unsigned\n");
    strbuf_push_cstr(out, "    mov r11d, 1\n");
    strbuf_push_cstr(out, "    neg rcx\n");
    strbuf_push_cstr(out, "cz_fmt_unsigned:\n");
    strbuf_push_cstr(out, "    lea r9, [rsp + 32]\n");
    strbuf_push_cstr(out, "    mov rax, rcx\n");
    strbuf_push_cstr(out, "    mov r10d, 10\n");
    strbuf_push_cstr(out, "    test rax, rax\n");
    strbuf_push_cstr(out, "    jnz cz_fmt_dig_loop\n");
    strbuf_push_cstr(out, "    dec r9\n");
    strbuf_push_fmt(out, "    mov %s [r9], 48\n", byte_p);
    strbuf_push_cstr(out, "    jmp cz_fmt_sign\n");
    strbuf_push_cstr(out, "cz_fmt_dig_loop:\n");
    strbuf_push_cstr(out, "    test rax, rax\n");
    strbuf_push_cstr(out, "    jz cz_fmt_sign\n");
    strbuf_push_cstr(out, "    xor edx, edx\n");
    strbuf_push_cstr(out, "    div r10\n");
    strbuf_push_cstr(out, "    add dl, 48\n");
    strbuf_push_cstr(out, "    dec r9\n");
    strbuf_push_fmt(out, "    mov %s [r9], dl\n", byte_p);
    strbuf_push_cstr(out, "    jmp cz_fmt_dig_loop\n");
    strbuf_push_cstr(out, "cz_fmt_sign:\n");
    strbuf_push_cstr(out, "    test r11d, r11d\n");
    strbuf_push_cstr(out, "    jz cz_fmt_emit_num\n");
    strbuf_push_cstr(out, "    dec r9\n");
    strbuf_push_fmt(out, "    mov %s [r9], 45\n", byte_p);
    strbuf_push_cstr(out, "cz_fmt_emit_num:\n");
    strbuf_push_cstr(out, "    mov rcx, r9\n");
    strbuf_push_cstr(out, "    lea rdx, [rsp + 32]\n");
    strbuf_push_cstr(out, "    sub rdx, r9\n");
    strbuf_push_cstr(out, "    call cz_rt_fmt_append_str\n");
    strbuf_push_cstr(out, "    add rsp, 40\n");
    strbuf_push_cstr(out, "    ret\n");
    if (d->is_masm) strbuf_push_cstr(out, "cz_rt_fmt_append_int endp\n");
    strbuf_push_char(out, '\n');

    /* cz_rt_fmt_finish() -> NUL-terminates current ring slot */
    strbuf_push_cstr(out, d->is_masm ? "cz_rt_fmt_finish proc\n" : "cz_rt_fmt_finish:\n");
    strbuf_push_fmt(out, "    %s", lea_buf);
    strbuf_push_fmt(out, "    %s", mov_pos_r9);
    strbuf_push_cstr(out, "    cmp r9, 16383\n");
    strbuf_push_cstr(out, "    ja cz_fmt_fin_done\n");
    strbuf_push_fmt(out, "    mov %s [r8 + r9], 0\n", byte_p);
    strbuf_push_cstr(out, "    inc r9\n");
    strbuf_push_fmt(out, "    %s", str_pos_r9);
    strbuf_push_cstr(out, "cz_fmt_fin_done:\n");
    strbuf_push_cstr(out, "    ret\n");
    if (d->is_masm) strbuf_push_cstr(out, "cz_rt_fmt_finish endp\n");
    strbuf_push_char(out, '\n');
}

static bool emit_function(
    StrBuf *out,
    const IrModule *mod,
    uint32_t fn_idx,
    const Win64Dialect *d,
    int opt_level,
    DiagList *diags
) {
    (void)diags;
    const IrFunc *fn = &mod->funcs[fn_idx];
    bool has_sret = type_needs_indirect_abi(fn->ret_type);
    uint32_t param_shift = has_sret ? 1u : 0u;

    RegAllocResult ra_storage;
    memset(&ra_storage, 0, sizeof(ra_storage));
    const RegAllocResult *ra = NULL;
    if (opt_level > 0 && regalloc_linear_scan(fn, &ra_storage)) {
        ra = &ra_storage;
    }

    size_t *offsets = (size_t *)calloc(fn->slot_count ? fn->slot_count : 1u, sizeof(size_t));
    if (!offsets) { regalloc_destroy(&ra_storage); return false; }

    uint32_t pushed_regs = ra ? ra->used_count : 0u;
    size_t saved_regs_bytes = (size_t)pushed_regs * 8u;
    /* Reserve [rbp - 8 .. rbp - saved_regs_bytes] for pushed callee-saved registers! */
    size_t local_bytes = saved_regs_bytes;
    size_t sret_off = 0;
    if (has_sret) {
        local_bytes = align_up(local_bytes, 8u) + 8u;
        sret_off = local_bytes;
    }
    for (uint32_t i = 0; i < fn->slot_count; i++) {
        if (ra && ra->slot_reg && ra->slot_reg[i] >= 0) {
            offsets[i] = 0; /* Lives in a callee-saved physical register — zero stack bytes! */
            continue;
        }
        uint32_t sz = type_slot_size(fn->slots[i].type);
        uint32_t al = type_slot_align(fn->slots[i].type);
        local_bytes = align_up(local_bytes, al);
        local_bytes += sz;
        offsets[i] = local_bytes;
    }

    uint32_t max_args = 4u;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_CALL || ins->op == IR_EXTERN_CALL) {
            bool call_sret = type_needs_indirect_abi(ins->type);
            uint32_t needed = ins->arg_count + (call_sret ? 1u : 0u);
            if (needed > max_args) max_args = needed;
        }
    }
    size_t out_area = align_up((size_t)max_args * 8u, 16u);
    /* Proof: entry RSP%16==8; push rbp => 0; total frame = saved_regs_bytes + frame_size == align_up(local_bytes+out_area,16) => 0. */
    size_t total_frame = align_up(local_bytes + out_area, 16u);
    size_t frame_size = total_frame - saved_regs_bytes;

    if (fn->is_event) {
        if (d->is_masm) strbuf_push_fmt(out, "cz_ev_%u proc\n", fn_idx);
        else            strbuf_push_fmt(out, "cz_ev_%u:\n", fn_idx);
    } else {
        if (d->is_masm) strbuf_push_fmt(out, "cz_fn_%.*s proc\n", (int)fn->name.len, fn->name.data);
        else            strbuf_push_fmt(out, "cz_fn_%.*s:\n", (int)fn->name.len, fn->name.data);
    }

    strbuf_push_cstr(out, "    push rbp\n");
    strbuf_push_cstr(out, "    mov rbp, rsp\n");
    if (ra) {
        for (uint32_t r = 0; r < CZ_REGALLOC_MAX_REGS; r++) {
            if (ra->used_reg[r]) strbuf_push_fmt(out, "    push %s\n", regalloc_phys_name64((int8_t)r));
        }
    }
    if (frame_size >= 4096u) {
        size_t pages = frame_size / 4096u;
        size_t rem = frame_size % 4096u;
        strbuf_push_fmt(out, "    mov r11d, %zu\n", pages);
        strbuf_push_fmt(out, "cz_stkprobe_%u:\n", fn_idx);
        strbuf_push_cstr(out, "    sub rsp, 4096\n");
        strbuf_push_fmt(out, "    test %s [rsp], rax\n", d->qword_ptr);
        strbuf_push_cstr(out, "    dec r11d\n");
        strbuf_push_fmt(out, "    jnz cz_stkprobe_%u\n", fn_idx);
        if (rem > 0) strbuf_push_fmt(out, "    sub rsp, %zu\n", rem);
    } else if (frame_size > 0) {
        strbuf_push_fmt(out, "    sub rsp, %zu\n", frame_size);
    }

    if (has_sret) {
        strbuf_push_fmt(out, "    mov %s [rbp - %zu], rcx\n", d->qword_ptr, sret_off);
    }

    /* Spill incoming parameters according to MS x64 ABI. */
    for (uint32_t i = 0; i < fn->slot_count; i++) {
        const IrSlot *slot = &fn->slots[i];
        if (!slot->is_param) continue;
        uint32_t abi_idx = slot->param_index + param_shift;
        size_t off = offsets[slot->id];
        if (type_needs_indirect_abi(slot->type)) {
            if (abi_idx < 4u) strbuf_push_fmt(out, "    mov r11, %s\n", arg_reg(abi_idx));
            else              strbuf_push_fmt(out, "    mov r11, %s [rbp + %u]\n", d->qword_ptr, 16u + 8u * abi_idx);
            strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", off);
            emit_copy_mem(out, d, "rax", "r11", type_slot_size(slot->type));
        } else if (type_is_float(slot->type)) {
            if (abi_idx < 4u) {
                emit_store_xmm(out, d, arg_xmm(abi_idx), slot->type, off);
            } else {
                strbuf_push_fmt(out, "    mov rax, %s [rbp + %u]\n", d->qword_ptr, 16u + 8u * abi_idx);
                emit_store_rax(out, d, slot->type, off);
            }
        } else {
            uint32_t sz = type_slot_size(slot->type);
            if (abi_idx < 4u) {
                if (sz == 1u)      strbuf_push_fmt(out, "    mov %s [rbp - %zu], %s\n", d->byte_ptr, off, arg_reg_8(abi_idx));
                else if (sz == 2u) strbuf_push_fmt(out, "    mov %s [rbp - %zu], %s\n", d->word_ptr, off, arg_reg_16(abi_idx));
                else if (sz == 4u) strbuf_push_fmt(out, "    mov %s [rbp - %zu], %s\n", d->dword_ptr, off, arg_reg_32(abi_idx));
                else               strbuf_push_fmt(out, "    mov %s [rbp - %zu], %s\n", d->qword_ptr, off, arg_reg(abi_idx));
            } else {
                strbuf_push_fmt(out, "    mov rax, %s [rbp + %u]\n", d->qword_ptr, 16u + 8u * abi_idx);
                emit_store_rax(out, d, slot->type, off);
            }
        }
    }

    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        switch (ins->op) {
            case IR_NOP:
                break;
            case IR_LABEL:
                strbuf_push_fmt(out, "cz_L%u_%u:\n", fn_idx, ins->label_id);
                break;
            case IR_JMP:
                strbuf_push_fmt(out, "    jmp cz_L%u_%u\n", fn_idx, ins->label_id);
                break;
            case IR_JMP_IF:
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                strbuf_push_cstr(out, "    test rax, rax\n");
                strbuf_push_fmt(out, "    jnz cz_L%u_%u\n", fn_idx, ins->label_id);
                break;
            case IR_JMP_UNLESS:
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                strbuf_push_cstr(out, "    test rax, rax\n");
                strbuf_push_fmt(out, "    jz cz_L%u_%u\n", fn_idx, ins->label_id);
                break;

            case IR_CONST_INT:
            case IR_CONST_BOOL:
            case IR_CONST_FLOAT:
                strbuf_push_fmt(out, "    mov rax, %llu\n", (unsigned long long)ins->imm_u64);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_CONST_NULL:
                strbuf_push_cstr(out, "    xor eax, eax\n");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_CONST_STR: {
                const IrString *s = &mod->strings[ins->str_id];
                size_t dst_off = offsets[ins->dst];
                emit_lea_str_label(out, d, "rax", s->id);
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off);
                strbuf_push_fmt(out, "    mov rax, %zu\n", s->data.len);
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off - 8u);
                break;
            }

            case IR_ZERO_MEM:
                strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->dst]);
                emit_zero_mem(out, d, "rax", (uint32_t)ins->imm_u64);
                break;

            case IR_COPY: {
                if (type_is_aggregate(ins->type)) {
                    strbuf_push_fmt(out, "    lea rcx, [rbp - %zu]\n", offsets[ins->a]);
                    strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->dst]);
                    emit_copy_mem(out, d, "rax", "rcx", type_slot_size(ins->type));
                } else {
                    emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                    emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                }
                break;
            }

            case IR_ADDR_OF:
                strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->a]);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_FIELD_PTR:
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                if (ins->imm_u64 > 0) {
                    strbuf_push_fmt(out, "    add rax, %llu\n", (unsigned long long)ins->imm_u64);
                }
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_INDEX_PTR:
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->b);
                strbuf_push_fmt(out, "    imul rax, %llu\n", (unsigned long long)ins->imm_u64);
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->a);
                strbuf_push_cstr(out, "    add rax, rcx\n");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_FENCE:
                strbuf_push_cstr(out, "    mfence\n");
                break;
            case IR_TRAP:
                strbuf_push_cstr(out, "    ud2\n");
                break;
            case IR_SIMD_DOT_F32:
            case IR_SIMD_DOT_F64:
            case IR_SIMD_BLEND_PREMUL:
                strbuf_push_cstr(out, "    ud2\n");
                break;
            case IR_ATOMIC_LOAD:
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->a);
                emit_load_scalar_addr(out, d, "rax", ins->type, "rcx");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_ATOMIC_STORE:
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->a);
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->b);
                strbuf_push_fmt(out, "    xchg %s [rcx], %s\n",
                                (ins->src_type && ins->src_type->size == 8u) ? d->qword_ptr : d->dword_ptr,
                                (ins->src_type && ins->src_type->size == 8u) ? "rax" : "eax");
                break;
            case IR_ATOMIC_FAA:
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->a);
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->b);
                strbuf_push_fmt(out, "    lock xadd %s [rcx], %s\n",
                                (ins->type && ins->type->size == 8u) ? d->qword_ptr : d->dword_ptr,
                                (ins->type && ins->type->size == 8u) ? "rax" : "eax");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_ATOMIC_CAS:
                emit_load_slot(out, d, "r10", fn, offsets, ra, ins->a);
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->args[0]);
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->b);
                strbuf_push_fmt(out, "    lock cmpxchg %s [r10], %s\n",
                                (ins->type && ins->type->size == 8u) ? d->qword_ptr : d->dword_ptr,
                                (ins->type && ins->type->size == 8u) ? "rcx" : "ecx");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_LOAD:
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->a);
                if (type_is_aggregate(ins->type)) {
                    strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->dst]);
                    emit_copy_mem(out, d, "rax", "rcx", type_slot_size(ins->type));
                } else {
                    emit_load_scalar_addr(out, d, "rax", ins->type, "rcx");
                    emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                }
                break;

            case IR_STORE:
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->a);
                if (type_is_aggregate(ins->src_type)) {
                    strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->b]);
                    emit_copy_mem(out, d, "rcx", "rax", type_slot_size(ins->src_type));
                } else {
                    emit_load_slot(out, d, "rax", fn, offsets, ra, ins->b);
                    emit_store_rax_addr(out, d, ins->src_type, "rcx");
                }
                break;

            case IR_STR_PTR:
                strbuf_push_fmt(out, "    mov rax, %s [rbp - %zu]\n", d->qword_ptr, offsets[ins->a]);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_STR_LEN:
                strbuf_push_fmt(out, "    mov rax, %s [rbp - %zu]\n", d->qword_ptr, offsets[ins->a] - 8u);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_CAST:
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_ITOF:
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                if (ins->type->kind == TY_F32) strbuf_push_cstr(out, "    cvtsi2ss xmm0, rax\n");
                else                           strbuf_push_cstr(out, "    cvtsi2sd xmm0, rax\n");
                emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                break;

            case IR_FTOI:
                emit_load_xmm(out, d, "xmm0", ins->src_type, offsets[ins->a]);
                if (ins->src_type->kind == TY_F32) strbuf_push_cstr(out, "    cvttss2si rax, xmm0\n");
                else                               strbuf_push_cstr(out, "    cvttsd2si rax, xmm0\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_FCAST:
                emit_load_xmm(out, d, "xmm0", ins->src_type, offsets[ins->a]);
                if (ins->src_type->kind == TY_F32 && ins->type->kind == TY_F64) {
                    strbuf_push_cstr(out, "    cvtss2sd xmm0, xmm0\n");
                } else if (ins->src_type->kind == TY_F64 && ins->type->kind == TY_F32) {
                    strbuf_push_cstr(out, "    cvtsd2ss xmm0, xmm0\n");
                }
                emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                break;

            case IR_NEG:
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                strbuf_push_cstr(out, "    neg rax\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_NOT:
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                if (ins->type && ins->type->kind == TY_BOOL) strbuf_push_cstr(out, "    xor eax, 1\n");
                else {
                    strbuf_push_cstr(out, "    not rax\n");
                    emit_narrow_rax(out, ins->type);
                }
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_ADD:
            case IR_SUB:
            case IR_MUL:
            case IR_AND:
            case IR_OR:
            case IR_XOR: {
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->b);
                if (ins->op == IR_ADD)      strbuf_push_cstr(out, "    add rax, rcx\n");
                else if (ins->op == IR_SUB) strbuf_push_cstr(out, "    sub rax, rcx\n");
                else if (ins->op == IR_MUL) strbuf_push_cstr(out, "    imul rax, rcx\n");
                else if (ins->op == IR_AND) strbuf_push_cstr(out, "    and rax, rcx\n");
                else if (ins->op == IR_OR)  strbuf_push_cstr(out, "    or rax, rcx\n");
                else                        strbuf_push_cstr(out, "    xor rax, rcx\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            }

            case IR_DIV:
            case IR_MOD: {
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->b);
                if (ins->type && ins->type->is_signed) {
                    strbuf_push_cstr(out, "    cqo\n    idiv rcx\n");
                } else {
                    strbuf_push_cstr(out, "    xor rdx, rdx\n    div rcx\n");
                }
                if (ins->op == IR_MOD) strbuf_push_cstr(out, "    mov rax, rdx\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            }

            case IR_SHL:
            case IR_SHR: {
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->b);
                if (ins->op == IR_SHL)                       strbuf_push_cstr(out, "    shl rax, cl\n");
                else if (ins->type && ins->type->is_signed)  strbuf_push_cstr(out, "    sar rax, cl\n");
                else                                         strbuf_push_cstr(out, "    shr rax, cl\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            }

            case IR_FNEG: {
                emit_load_xmm(out, d, "xmm1", ins->type, offsets[ins->a]);
                strbuf_push_cstr(out, "    xorpd xmm0, xmm0\n");
                strbuf_push_cstr(out, (ins->type->kind == TY_F32) ? "    subss xmm0, xmm1\n" : "    subsd xmm0, xmm1\n");
                emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                break;
            }

            case IR_FADD:
            case IR_FSUB:
            case IR_FMUL:
            case IR_FDIV: {
                bool f32 = (ins->type->kind == TY_F32);
                emit_load_xmm(out, d, "xmm0", ins->type, offsets[ins->a]);
                emit_load_xmm(out, d, "xmm1", ins->type, offsets[ins->b]);
                if (ins->op == IR_FADD)      strbuf_push_cstr(out, f32 ? "    addss xmm0, xmm1\n" : "    addsd xmm0, xmm1\n");
                else if (ins->op == IR_FSUB) strbuf_push_cstr(out, f32 ? "    subss xmm0, xmm1\n" : "    subsd xmm0, xmm1\n");
                else if (ins->op == IR_FMUL) strbuf_push_cstr(out, f32 ? "    mulss xmm0, xmm1\n" : "    mulsd xmm0, xmm1\n");
                else                         strbuf_push_cstr(out, f32 ? "    divss xmm0, xmm1\n" : "    divsd xmm0, xmm1\n");
                emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                break;
            }

            case IR_CMP_EQ:
            case IR_CMP_NE:
            case IR_CMP_LT:
            case IR_CMP_LE:
            case IR_CMP_GT:
            case IR_CMP_GE: {
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->b);
                bool is_signed = ins->src_type ? ins->src_type->is_signed : false;
                strbuf_push_cstr(out, "    cmp rax, rcx\n");
                strbuf_push_fmt(out, "    set%s al\n", cmp_cc(ins->op, is_signed));
                strbuf_push_cstr(out, "    movzx eax, al\n");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            }

            case IR_FCMP_EQ:
            case IR_FCMP_NE:
            case IR_FCMP_LT:
            case IR_FCMP_LE:
            case IR_FCMP_GT:
            case IR_FCMP_GE: {
                bool f32 = (ins->src_type && ins->src_type->kind == TY_F32);
                emit_load_xmm(out, d, "xmm0", ins->src_type, offsets[ins->a]);
                emit_load_xmm(out, d, "xmm1", ins->src_type, offsets[ins->b]);
                strbuf_push_cstr(out, f32 ? "    ucomiss xmm0, xmm1\n" : "    ucomisd xmm0, xmm1\n");
                const char *cc = "e";
                if (ins->op == IR_FCMP_NE)      cc = "ne";
                else if (ins->op == IR_FCMP_LT) cc = "b";
                else if (ins->op == IR_FCMP_LE) cc = "be";
                else if (ins->op == IR_FCMP_GT) cc = "a";
                else if (ins->op == IR_FCMP_GE) cc = "ae";
                strbuf_push_fmt(out, "    set%s al\n", cc);
                strbuf_push_cstr(out, "    movzx eax, al\n");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            }

            case IR_CALL:
            case IR_CALL_IND:
            case IR_EXTERN_CALL: {
                bool call_sret = type_needs_indirect_abi(ins->type);
                emit_call_args(out, d, fn, offsets, ra, ins, call_sret);
                if (ins->op == IR_CALL) {
                    const IrFunc *callee = &mod->funcs[ins->sym_index];
                    strbuf_push_fmt(out, "    call cz_fn_%.*s\n", (int)callee->name.len, callee->name.data);
                } else if (ins->op == IR_CALL_IND) {
                    emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                    strbuf_push_cstr(out, "    call rax\n");
                } else {
                    const IrExtern *ext = &mod->externs[ins->sym_index];
                    strbuf_push_fmt(out, "    call %.*s\n", (int)ext->sym_name.len, ext->sym_name.data);
                }
                if (ins->dst >= 0 && !call_sret) {
                    if (type_is_float(ins->type)) {
                        emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                    } else {
                        emit_narrow_rax(out, ins->type);
                        emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                    }
                }
                break;
            }

            case IR_FMT_BEGIN: {
                size_t dst_off = offsets[ins->dst];
                strbuf_push_cstr(out, "    call cz_rt_fmt_begin\n");
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off);
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], 0\n", d->qword_ptr, dst_off - 8u);
                break;
            }
            case IR_FMT_APPEND_STR: {
                size_t dst_off = offsets[ins->dst];
                size_t src_off = offsets[ins->a];
                strbuf_push_fmt(out, "    mov rcx, %s [rbp - %zu]\n", d->qword_ptr, src_off);
                strbuf_push_fmt(out, "    mov rdx, %s [rbp - %zu]\n", d->qword_ptr, src_off - 8u);
                strbuf_push_cstr(out, "    call cz_rt_fmt_append_str\n");
                strbuf_push_fmt(out, "    add %s [rbp - %zu], rax\n", d->qword_ptr, dst_off - 8u);
                break;
            }
            case IR_FMT_APPEND_INT: {
                size_t dst_off = offsets[ins->dst];
                emit_load_slot(out, d, "rcx", fn, offsets, ra, ins->a);
                int mode = 0;
                if (ins->src_type && ins->src_type->kind == TY_BOOL) mode = 2;
                else if (ins->src_type && ins->src_type->is_signed)  mode = 1;
                strbuf_push_fmt(out, "    mov edx, %d\n", mode);
                strbuf_push_cstr(out, "    call cz_rt_fmt_append_int\n");
                strbuf_push_fmt(out, "    add %s [rbp - %zu], rax\n", d->qword_ptr, dst_off - 8u);
                break;
            }
            case IR_FMT_FINISH:
                strbuf_push_cstr(out, "    call cz_rt_fmt_finish\n");
                break;

            case IR_ASM: {
                /* Emit each trimmed non-empty line inside asm { ... } verbatim with 4-space indent. */
                StrView r = ins->raw_asm;
                size_t p = 0;
                while (p < r.len) {
                    while (p < r.len && (r.data[p] == ' ' || r.data[p] == '\t' || r.data[p] == '\r' || r.data[p] == '\n')) {
                        p++;
                    }
                    if (p >= r.len) break;
                    size_t start = p;
                    while (p < r.len && r.data[p] != '\n' && r.data[p] != '\r') {
                        p++;
                    }
                    size_t end = p;
                    while (end > start && (r.data[end - 1u] == ' ' || r.data[end - 1u] == '\t')) {
                        end--;
                    }
                    if (end > start) {
                        strbuf_push_cstr(out, "    ");
                        strbuf_push_bytes(out, r.data + start, end - start);
                        strbuf_push_char(out, '\n');
                    }
                }
                break;
            }

            case IR_LOAD_GLOBAL:
                if (d->is_masm) strbuf_push_fmt(out, "    lea rcx, cz_state_%u\n", ins->sym_index);
                else            strbuf_push_fmt(out, "    lea rcx, [rel cz_state_%u]\n", ins->sym_index);
                emit_load_scalar_addr(out, d, "rax", ins->type, "rcx");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_STORE_GLOBAL:
                if (d->is_masm) strbuf_push_fmt(out, "    lea rcx, cz_state_%u\n", ins->sym_index);
                else            strbuf_push_fmt(out, "    lea rcx, [rel cz_state_%u]\n", ins->sym_index);
                emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                emit_store_rax_addr(out, d, ins->src_type, "rcx");
                break;

            case IR_ADDR_GLOBAL:
                if (d->is_masm) strbuf_push_fmt(out, "    lea rax, cz_state_%u\n", ins->sym_index);
                else            strbuf_push_fmt(out, "    lea rax, [rel cz_state_%u]\n", ins->sym_index);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_ADDR_FN: {
                const IrFunc *tf = &mod->funcs[ins->sym_index];
                if (d->is_masm) strbuf_push_fmt(out, "    lea rax, cz_fn_%.*s\n", (int)tf->name.len, tf->name.data);
                else            strbuf_push_fmt(out, "    lea rax, [rel cz_fn_%.*s]\n", (int)tf->name.len, tf->name.data);
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;
            }

            case IR_UI_SET_TEXT: {
                size_t s_off = offsets[ins->a];
                strbuf_push_fmt(out, "    mov ecx, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_fmt(out, "    mov rdx, %s [rbp - %zu]\n", d->qword_ptr, s_off);
                strbuf_push_fmt(out, "    mov r8, %s [rbp - %zu]\n", d->qword_ptr, s_off - 8u);
                strbuf_push_cstr(out, "    call cz_ui_set_text\n");
                break;
            }

            case IR_UI_GET_TEXT: {
                size_t dst_off = offsets[ins->dst];
                strbuf_push_fmt(out, "    mov ecx, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_get_text\n");
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off);
                strbuf_push_fmt(out, "    mov ecx, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_get_text_len\n");
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off - 8u);
                break;
            }

            case IR_UI_SET_VALUE:
                emit_load_slot(out, d, "rdx", fn, offsets, ra, ins->a);
                strbuf_push_fmt(out, "    mov ecx, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_set_value\n");
                break;

            case IR_UI_GET_VALUE:
                strbuf_push_fmt(out, "    mov ecx, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_get_value\n");
                emit_store_slot_rax(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_UI_MARK_DIRTY:
                strbuf_push_fmt(out, "    mov ecx, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_mark_dirty\n");
                break;

            case IR_RET:
                if (ins->a >= 0) {
                    if (has_sret) {
                        strbuf_push_fmt(out, "    mov rax, %s [rbp - %zu]\n", d->qword_ptr, sret_off);
                        strbuf_push_fmt(out, "    lea rcx, [rbp - %zu]\n", offsets[ins->a]);
                        emit_copy_mem(out, d, "rax", "rcx", type_slot_size(fn->ret_type));
                    } else if (type_is_float(fn->ret_type)) {
                        emit_load_xmm(out, d, "xmm0", fn->ret_type, offsets[ins->a]);
                    } else {
                        emit_load_slot(out, d, "rax", fn, offsets, ra, ins->a);
                    }
                }
                strbuf_push_fmt(out, "    jmp cz_epilogue_%u\n", fn_idx);
                break;
        }
    }

    strbuf_push_fmt(out, "cz_epilogue_%u:\n", fn_idx);
    if (frame_size > 0) strbuf_push_fmt(out, "    add rsp, %zu\n", frame_size);
    if (ra) {
        for (int32_t r = (int32_t)CZ_REGALLOC_MAX_REGS - 1; r >= 0; r--) {
            if (ra->used_reg[r]) strbuf_push_fmt(out, "    pop %s\n", regalloc_phys_name64((int8_t)r));
        }
    }
    strbuf_push_cstr(out, "    pop rbp\n    ret\n");
    if (d->is_masm) {
        if (fn->is_event) strbuf_push_fmt(out, "cz_ev_%u endp\n", fn_idx);
        else              strbuf_push_fmt(out, "cz_fn_%.*s endp\n", (int)fn->name.len, fn->name.data);
    }
    strbuf_push_char(out, '\n');

    regalloc_destroy(&ra_storage);
    free(offsets);
    return true;
}

typedef struct FlatUiNode {
    int32_t kind;
    int32_t parent_idx;
    int32_t widget_id;
    int32_t padding;
    int32_t gap;
    int32_t font_size;
    int32_t font_bold;
    uint32_t color_rgb;
    StrView text;
} FlatUiNode;

static void flatten_czi(
    const CziNode *n,
    int32_t parent_idx,
    FlatUiNode **arr,
    size_t *count,
    size_t *cap
) {
    FlatUiNode f;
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
    else if (str_eq_cstr(n->kind, "table"))    f.kind = 12;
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
        FlatUiNode *grown = (FlatUiNode *)realloc(*arr, nc * sizeof(FlatUiNode));
        if (!grown) return;
        *arr = grown; *cap = nc;
    }
    int32_t my_idx = (int32_t)(*count);
    (*arr)[(*count)++] = f;

    for (size_t i = 0; i < n->child_count; i++) {
        flatten_czi(n->children[i], my_idx, arr, count, cap);
    }
}

static void emit_c_bytes_label(StrBuf *out, const char *label, StrView text) {
    strbuf_push_fmt(out, "%s", label);
    size_t total = text.len + 1u;
    for (size_t b = 0; b < total; b++) {
        if (b % 16u == 0u) strbuf_push_cstr(out, b == 0u ? " db " : "\n    db ");
        else               strbuf_push_cstr(out, ", ");
        unsigned byte = (b < text.len) ? (unsigned)(unsigned char)text.data[b] : 0u;
        strbuf_push_fmt(out, "%u", byte);
    }
    strbuf_push_char(out, '\n');
}

static void emit_ui_descriptors(StrBuf *out, const IrModule *mod, const Win64Dialect *d) {
    if (!mod->ui_doc || mod->ui_doc->decl_count == 0) return;
    const CziDecl *win = NULL;
    for (size_t i = 0; i < mod->ui_doc->decl_count; i++) {
        if (!mod->ui_doc->decls[i]->is_component) { win = mod->ui_doc->decls[i]; break; }
    }
    if (!win) return;

    FlatUiNode *nodes = NULL;
    size_t ncount = 0, ncap = 0;
    for (size_t c = 0; c < win->child_count; c++) {
        flatten_czi(win->children[c], -1, &nodes, &ncount, &ncap);
    }

    const CziProp *tp = czi_find_prop(win->props, win->prop_count, "title");
    const CziProp *wp = czi_find_prop(win->props, win->prop_count, "width");
    const CziProp *hp = czi_find_prop(win->props, win->prop_count, "height");
    const CziProp *th = czi_find_prop(win->props, win->prop_count, "theme");
    StrView title = (tp && tp->kind == CZI_VAL_STRING) ? tp->str_val : win->name;
    int32_t width = (wp && wp->kind == CZI_VAL_INT) ? (int32_t)wp->int_val : 400;
    int32_t height = (hp && hp->kind == CZI_VAL_INT) ? (int32_t)hp->int_val : 260;
    int32_t dark = (th && str_eq_cstr(th->str_val, "light")) ? 0 : 1;
    unsigned int wf = CZ_WF_DEFAULT;
    const CziProp *wp2;
    if ((wp2 = czi_find_prop(win->props, win->prop_count, "style")) && (wp2->kind == CZI_VAL_STRING || wp2->kind == CZI_VAL_IDENT)) {
        wf = cz_win_flags_from_style(cz_win_style_from_str(wp2->str_val.data, wp2->str_val.len));
    }
    if ((wp2 = czi_find_prop(win->props, win->prop_count, "resize")) && wp2->kind == CZI_VAL_BOOL) { if (wp2->bool_val) wf |= CZ_WF_RESIZE; else wf &= ~CZ_WF_RESIZE; }
    if ((wp2 = czi_find_prop(win->props, win->prop_count, "minimize")) && wp2->kind == CZI_VAL_BOOL) { if (wp2->bool_val) wf |= CZ_WF_MINIMIZE; else wf &= ~CZ_WF_MINIMIZE; }
    if ((wp2 = czi_find_prop(win->props, win->prop_count, "maximize")) && wp2->kind == CZI_VAL_BOOL) { if (wp2->bool_val) wf |= CZ_WF_MAXIMIZE; else wf &= ~CZ_WF_MAXIMIZE; }
    if ((wp2 = czi_find_prop(win->props, win->prop_count, "close")) && wp2->kind == CZI_VAL_BOOL) { if (wp2->bool_val) wf |= CZ_WF_CLOSE; else wf &= ~CZ_WF_CLOSE; }
    if ((wp2 = czi_find_prop(win->props, win->prop_count, "topmost")) && wp2->kind == CZI_VAL_BOOL) { if (wp2->bool_val) wf |= CZ_WF_TOPMOST; else wf &= ~CZ_WF_TOPMOST; }

    strbuf_push_cstr(out, d->is_masm ? ".const\n" : "section .rdata\n");
    emit_c_bytes_label(out, "cz_ui_title_0", title);
    for (size_t i = 0; i < ncount; i++) {
        if (nodes[i].text.len > 0) {
            char lbl[32];
            snprintf(lbl, sizeof(lbl), "cz_ui_txt_%zu", i);
            emit_c_bytes_label(out, lbl, nodes[i].text);
        }
    }
    strbuf_push_char(out, '\n');

    /* Use .data (not .rdata) so relocations to handler code pointers work cleanly in both MASM and NASM. */
    strbuf_push_cstr(out, d->is_masm ? ".data\n" : "section .data\n");
    strbuf_push_cstr(out, d->is_masm ? "align 8\n" : "align 8\n");
    strbuf_push_cstr(out, "cz_ui_nodes_0:\n");
    for (size_t i = 0; i < ncount; i++) {
        const FlatUiNode *fn = &nodes[i];
        int32_t click_idx = -1;
        if (fn->widget_id >= 0) {
            for (uint32_t fi = 0; fi < mod->func_count; fi++) {
                if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == fn->widget_id) {
                    click_idx = (int32_t)fi;
                    break;
                }
            }
        }
        strbuf_push_fmt(out, "    dd %d, %d, %d, %d, %d, %d, %d, %u\n",
                        fn->kind, fn->parent_idx, fn->widget_id, fn->padding,
                        fn->gap, fn->font_size, fn->font_bold, fn->color_rgb);
        if (fn->text.len > 0) strbuf_push_fmt(out, "    dq cz_ui_txt_%zu\n", i);
        else                  strbuf_push_cstr(out, "    dq 0\n");
        if (click_idx >= 0)   strbuf_push_fmt(out, "    dq cz_ev_%d\n", click_idx);
        else                  strbuf_push_cstr(out, "    dq 0\n");
    }

    int32_t load_idx = -1;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == -1) {
            load_idx = (int32_t)fi;
            break;
        }
    }
    strbuf_push_cstr(out, "cz_ui_win_0:\n");
    strbuf_push_cstr(out, "    dq cz_ui_title_0\n");
    strbuf_push_fmt(out, "    dd %d, %d, %d, 0\n", width, height, dark);
    if (load_idx >= 0) strbuf_push_fmt(out, "    dq cz_ev_%d\n", load_idx);
    else               strbuf_push_cstr(out, "    dq 0\n");
    if (ncount > 0)    strbuf_push_cstr(out, "    dq cz_ui_nodes_0\n");
    else               strbuf_push_cstr(out, "    dq 0\n");
    strbuf_push_fmt(out, "    dd %zu, %u\n\n", ncount, wf);

    free(nodes);
}

bool emit_x64_win(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags) {
    if (!mod || !opts || !out_asm) return false;
    Win64Dialect d = get_dialect(opts->dialect);

    strbuf_push_cstr(out_asm, "; Generated by Cz-lang v0.6 (win-x64, MS x64 ABI, zero-CRT)\n");
    if (!d.is_masm) strbuf_push_cstr(out_asm, "bits 64\ndefault rel\n\n");
    else            strbuf_push_cstr(out_asm, "\n");

    for (uint32_t i = 0; i < mod->extern_count; i++) {
        const IrExtern *ex = &mod->externs[i];
        if (d.is_masm) strbuf_push_fmt(out_asm, "extern %.*s:proc\n", (int)ex->sym_name.len, ex->sym_name.data);
        else           strbuf_push_fmt(out_asm, "extern %.*s\n", (int)ex->sym_name.len, ex->sym_name.data);
    }
    if (mod->ui_doc != NULL) {
        if (d.is_masm) {
            strbuf_push_cstr(out_asm, "extern cz_ui_run:proc\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_set_text:proc\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_get_text:proc\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_get_text_len:proc\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_set_value:proc\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_get_value:proc\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_set_timer:proc\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_mark_dirty:proc\n");
        } else {
            strbuf_push_cstr(out_asm, "extern cz_ui_run\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_set_text\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_get_text\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_get_text_len\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_set_value\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_get_value\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_set_timer\n");
            strbuf_push_cstr(out_asm, "extern cz_ui_mark_dirty\n");
        }
    }
    if (mod->extern_count > 0 || mod->ui_doc != NULL) strbuf_push_char(out_asm, '\n');

    if (mod->global_count > 0) {
        strbuf_push_cstr(out_asm, d.is_masm ? ".data\n" : "section .data\n");
        strbuf_push_cstr(out_asm, "align 8\n");
        for (uint32_t i = 0; i < mod->global_count; i++) {
            strbuf_push_fmt(out_asm, "cz_state_%u dq %llu\n", i, (unsigned long long)mod->globals[i].init_u64);
        }
        strbuf_push_char(out_asm, '\n');
    }

    emit_string_pool(out_asm, mod, &d);
    if (mod->ui_doc != NULL) {
        emit_ui_descriptors(out_asm, mod, &d);
    }
    if (mod->needs_fmt_rt) {
        emit_fmt_runtime(out_asm, &d);
    } else {
        strbuf_push_cstr(out_asm, d.is_masm ? ".code\n\n" : "section .text\n\n");
    }

    for (uint32_t i = 0; i < mod->func_count; i++) {
        if (!emit_function(out_asm, mod, i, &d, opts->opt_level, diags)) return false;
    }

    if (mod->main_func_index >= 0) {
        const IrFunc *main_fn = &mod->funcs[mod->main_func_index];
        if (d.is_masm) strbuf_push_cstr(out_asm, "public _start\n_start proc\n");
        else           strbuf_push_cstr(out_asm, "global _start\n_start:\n");
        strbuf_push_cstr(out_asm, "    sub rsp, 40\n");
        strbuf_push_fmt(out_asm, "    call cz_fn_%.*s\n", (int)main_fn->name.len, main_fn->name.data);
        if (!main_fn->ret_type || main_fn->ret_type->kind == TY_VOID) {
            strbuf_push_cstr(out_asm, "    xor ecx, ecx\n");
        } else {
            strbuf_push_cstr(out_asm, "    mov ecx, eax\n");
        }
        strbuf_push_cstr(out_asm, "    call ExitProcess\n");
        if (d.is_masm) strbuf_push_cstr(out_asm, "    db 0Fh, 0Bh\n_start endp\nend\n");
        else           strbuf_push_cstr(out_asm, "    ud2\n");
    } else if (mod->ui_doc != NULL) {
        if (d.is_masm) strbuf_push_cstr(out_asm, "public _start\n_start proc\n");
        else           strbuf_push_cstr(out_asm, "global _start\n_start:\n");
        strbuf_push_cstr(out_asm, "    sub rsp, 40\n");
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
                if (d.is_masm) strbuf_push_fmt(out_asm, "    lea rcx, cz_ev_%u\n", fi);
                else           strbuf_push_fmt(out_asm, "    lea rcx, [rel cz_ev_%u]\n", fi);
                strbuf_push_fmt(out_asm, "    mov edx, %d\n    call cz_ui_set_timer\n", tick_ms);
                break;
            }
        }
        if (d.is_masm) strbuf_push_cstr(out_asm, "    lea rcx, cz_ui_win_0\n");
        else           strbuf_push_cstr(out_asm, "    lea rcx, [rel cz_ui_win_0]\n");
        strbuf_push_cstr(out_asm, "    call cz_ui_run\n");
        strbuf_push_cstr(out_asm, "    mov ecx, eax\n");
        strbuf_push_cstr(out_asm, "    call ExitProcess\n");
        if (d.is_masm) strbuf_push_cstr(out_asm, "    db 0Fh, 0Bh\n_start endp\nend\n");
        else           strbuf_push_cstr(out_asm, "    ud2\n");
    } else if (d.is_masm) {
        strbuf_push_cstr(out_asm, "end\n");
    }
    return true;
}

static const BackendTarget BACKEND_WIN_X64     = { "win-x64",     emit_x64_win };
static const BackendTarget BACKEND_LINUX_X64   = { "linux-x64",   emit_x64_linux };
static const BackendTarget BACKEND_LINUX_ARM64 = { "linux-arm64", emit_arm64 };

const BackendTarget *backend_find(const char *target_name) {
    if (!target_name || strcmp(target_name, "win-x64") == 0) return &BACKEND_WIN_X64;
    if (strcmp(target_name, "linux-x64") == 0)               return &BACKEND_LINUX_X64;
    if (strcmp(target_name, "linux-arm64") == 0)             return &BACKEND_LINUX_ARM64;
    return NULL;
}
