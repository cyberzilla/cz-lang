#include "backend.h"
#include "regalloc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * SysV AMD64 ABI Emitter for Linux x86-64 (ELF64, zero-CRT).
 * Supports both:
 *   - ASM_DIALECT_NASM (blueprint default: nasm -f elf64)
 *   - ASM_DIALECT_GAS  (GAS .intel_syntax noprefix for zig cc -target x86_64-linux-musl -nostdlib)
 */

typedef struct LinuxDialect {
    bool is_gas;
    const char *qword_ptr;
    const char *dword_ptr;
    const char *word_ptr;
    const char *byte_ptr;
    const char *sec_bss;
    const char *sec_rodata;
    const char *sec_data;
    const char *sec_text;
    const char *dir_global;
    const char *dir_byte;
    const char *dir_quad;
    const char *dir_resb;
    const char *dir_align8;
} LinuxDialect;

static LinuxDialect get_linux_dialect(AsmDialect d) {
    LinuxDialect l;
    l.is_gas = (d == ASM_DIALECT_GAS);
    if (l.is_gas) {
        l.qword_ptr  = "qword ptr";
        l.dword_ptr  = "dword ptr";
        l.word_ptr   = "word ptr";
        l.byte_ptr   = "byte ptr";
        l.sec_bss    = ".bss\n";
        l.sec_rodata = ".section .rodata\n";
        l.sec_data   = ".data\n";
        l.sec_text   = ".text\n\n";
        l.dir_global = ".globl";
        l.dir_byte   = ".byte";
        l.dir_quad   = ".quad";
        l.dir_resb   = ".space";
        l.dir_align8 = ".p2align 3\n";
    } else {
        l.qword_ptr  = "qword";
        l.dword_ptr  = "dword";
        l.word_ptr   = "word";
        l.byte_ptr   = "byte";
        l.sec_bss    = "section .bss\n";
        l.sec_rodata = "section .rodata\n";
        l.sec_data   = "section .data\n";
        l.sec_text   = "section .text\n\n";
        l.dir_global = "global";
        l.dir_byte   = "db";
        l.dir_quad   = "dq";
        l.dir_resb   = "resb";
        l.dir_align8 = "align 8\n";
    }
    return l;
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

/* SysV integer/pointer argument registers (6 GPRs). */
static const char *sysv_gpr64(uint32_t i) {
    static const char *R[] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };
    return i < 6u ? R[i] : NULL;
}
static const char *sysv_gpr32(uint32_t i) {
    static const char *R[] = { "edi", "esi", "edx", "ecx", "r8d", "r9d" };
    return i < 6u ? R[i] : NULL;
}
static const char *sysv_gpr16(uint32_t i) {
    static const char *R[] = { "di", "si", "dx", "cx", "r8w", "r9w" };
    return i < 6u ? R[i] : NULL;
}
static const char *sysv_gpr8(uint32_t i) {
    static const char *R[] = { "dil", "sil", "dl", "cl", "r8b", "r9b" };
    return i < 6u ? R[i] : NULL;
}
static const char *sysv_xmm(uint32_t i) {
    static const char *X[] = { "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7" };
    return i < 8u ? X[i] : NULL;
}

static void emit_lea_rip(StrBuf *out, const LinuxDialect *d, const char *reg64, const char *sym) {
    if (d->is_gas) strbuf_push_fmt(out, "    lea %s, [rip + %s]\n", reg64, sym);
    else           strbuf_push_fmt(out, "    lea %s, [rel %s]\n", reg64, sym);
}

static void emit_copy_mem(StrBuf *out, const LinuxDialect *d, const char *dst_reg, const char *src_reg, uint32_t size) {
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

static void emit_zero_mem(StrBuf *out, const LinuxDialect *d, const char *dst_reg, uint32_t size) {
    strbuf_push_cstr(out, "    xor r10d, r10d\n");
    uint32_t off = 0;
    while (off + 8u <= size) { strbuf_push_fmt(out, "    mov %s [%s + %u], r10\n", d->qword_ptr, dst_reg, off); off += 8u; }
    if (off + 4u <= size)    { strbuf_push_fmt(out, "    mov %s [%s + %u], r10d\n", d->dword_ptr, dst_reg, off); off += 4u; }
    if (off + 2u <= size)    { strbuf_push_fmt(out, "    mov %s [%s + %u], r10w\n", d->word_ptr, dst_reg, off); off += 2u; }
    if (off + 1u <= size)    { strbuf_push_fmt(out, "    mov %s [%s + %u], r10b\n", d->byte_ptr, dst_reg, off); }
}

static void emit_load_scalar_addr(StrBuf *out, const LinuxDialect *d, const char *reg64, const Type *t, const char *addr) {
    uint32_t sz = type_slot_size(t);
    bool is_signed = t && !type_is_float(t) ? t->is_signed : false;
    const char *reg32 = (strcmp(reg64, "rcx") == 0) ? "ecx" : "eax";
    if (sz == 1u) {
        strbuf_push_fmt(out, "    %s %s, %s [%s]\n", is_signed ? "movsx" : "movzx", reg64, d->byte_ptr, addr);
    } else if (sz == 2u) {
        strbuf_push_fmt(out, "    %s %s, %s [%s]\n", is_signed ? "movsx" : "movzx", reg64, d->word_ptr, addr);
    } else if (sz == 4u) {
        if (is_signed) strbuf_push_fmt(out, "    movsxd %s, %s [%s]\n", reg64, d->dword_ptr, addr);
        else           strbuf_push_fmt(out, "    mov %s, %s [%s]\n", reg32, d->dword_ptr, addr);
    } else {
        strbuf_push_fmt(out, "    mov %s, %s [%s]\n", reg64, d->qword_ptr, addr);
    }
}

static void emit_store_rax_addr(StrBuf *out, const LinuxDialect *d, const Type *t, const char *addr) {
    uint32_t sz = type_slot_size(t);
    if (sz == 1u)      strbuf_push_fmt(out, "    mov %s [%s], al\n", d->byte_ptr, addr);
    else if (sz == 2u) strbuf_push_fmt(out, "    mov %s [%s], ax\n", d->word_ptr, addr);
    else if (sz == 4u) strbuf_push_fmt(out, "    mov %s [%s], eax\n", d->dword_ptr, addr);
    else               strbuf_push_fmt(out, "    mov %s [%s], rax\n", d->qword_ptr, addr);
}

static void emit_load_reg(StrBuf *out, const LinuxDialect *d, const char *reg64, const Type *t, size_t off) {
    char addr[64];
    snprintf(addr, sizeof(addr), "rbp - %zu", off);
    emit_load_scalar_addr(out, d, reg64, t, addr);
}

static void emit_store_rax(StrBuf *out, const LinuxDialect *d, const Type *t, size_t off) {
    char addr[64];
    snprintf(addr, sizeof(addr), "rbp - %zu", off);
    emit_store_rax_addr(out, d, t, addr);
}

static void emit_load_xmm(StrBuf *out, const LinuxDialect *d, const char *xmm, const Type *t, size_t off) {
    if (t && t->kind == TY_F32) strbuf_push_fmt(out, "    movss %s, %s [rbp - %zu]\n", xmm, d->dword_ptr, off);
    else                        strbuf_push_fmt(out, "    movsd %s, %s [rbp - %zu]\n", xmm, d->qword_ptr, off);
}

static void emit_store_xmm(StrBuf *out, const LinuxDialect *d, const char *xmm, const Type *t, size_t off) {
    if (t && t->kind == TY_F32) strbuf_push_fmt(out, "    movss %s [rbp - %zu], %s\n", d->dword_ptr, off, xmm);
    else                        strbuf_push_fmt(out, "    movsd %s [rbp - %zu], %s\n", d->qword_ptr, off, xmm);
}

static void emit_narrow_rax(StrBuf *out, const Type *t) {
    if (!t || type_is_aggregate(t) || type_is_float(t)) return;
    switch (t->kind) {
        case TY_BOOL:
            strbuf_push_cstr(out, "    test rax, rax\n    setne al\n    movzx eax, al\n");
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

static void emit_string_pool(StrBuf *out, const IrModule *mod, const LinuxDialect *d) {
    if (mod->string_count == 0) return;
    strbuf_push_cstr(out, d->sec_rodata);
    for (uint32_t i = 0; i < mod->string_count; i++) {
        const IrString *s = &mod->strings[i];
        strbuf_push_fmt(out, "cz_str_%u:", s->id);
        size_t total = s->data.len + 1u;
        for (size_t b = 0; b < total; b++) {
            if (b % 16u == 0u) strbuf_push_fmt(out, b == 0u ? " %s " : "\n    %s ", d->dir_byte);
            else               strbuf_push_cstr(out, ", ");
            unsigned byte = (b < s->data.len) ? (unsigned)(unsigned char)s->data.data[b] : 0u;
            strbuf_push_fmt(out, "%u", byte);
        }
        strbuf_push_char(out, '\n');
    }
    strbuf_push_char(out, '\n');
}

/* Minimal zero-CRT Linux string interpolation runtime (SysV AMD64 ABI: rdi, rsi). */
static void emit_fmt_runtime_linux(StrBuf *out, const LinuxDialect *d) {
    strbuf_push_cstr(out, d->sec_bss);
    strbuf_push_fmt(out, "cz_fmt_buf: %s 16384\n", d->dir_resb);
    strbuf_push_fmt(out, "cz_fmt_pos: %s 8\n\n", d->dir_resb);

    strbuf_push_cstr(out, d->sec_rodata);
    strbuf_push_fmt(out, "cz_rt_true: %s 116, 114, 117, 101\n", d->dir_byte);
    strbuf_push_fmt(out, "cz_rt_false: %s 102, 97, 108, 115, 101\n\n", d->dir_byte);

    strbuf_push_cstr(out, d->sec_text);

    strbuf_push_cstr(out, "cz_rt_fmt_begin:\n");
    strbuf_push_cstr(out, d->is_gas ? "    mov r9, qword ptr [rip + cz_fmt_pos]\n"
                                    : "    mov r9, qword [rel cz_fmt_pos]\n");
    strbuf_push_cstr(out, "    cmp r9, 12288\n    jbe cz_fmt_beg_ok\n    xor r9d, r9d\n");
    strbuf_push_cstr(out, d->is_gas ? "    mov qword ptr [rip + cz_fmt_pos], 0\n"
                                    : "    mov qword [rel cz_fmt_pos], 0\n");
    strbuf_push_cstr(out, "cz_fmt_beg_ok:\n");
    emit_lea_rip(out, d, "r8", "cz_fmt_buf");
    strbuf_push_cstr(out, "    lea rax, [r8 + r9]\n    ret\n\n");

    /* cz_rt_fmt_append_str(rdi = ptr, rsi = len) -> rax = copied */
    strbuf_push_cstr(out, "cz_rt_fmt_append_str:\n");
    emit_lea_rip(out, d, "r8", "cz_fmt_buf");
    strbuf_push_cstr(out, d->is_gas ? "    mov r9, qword ptr [rip + cz_fmt_pos]\n"
                                    : "    mov r9, qword [rel cz_fmt_pos]\n");
    strbuf_push_cstr(out, "    xor eax, eax\ncz_fmt_cp_loop:\n");
    strbuf_push_cstr(out, "    test rsi, rsi\n    jz cz_fmt_cp_done\n");
    strbuf_push_cstr(out, "    cmp r9, 16383\n    jae cz_fmt_cp_done\n");
    strbuf_push_fmt(out, "    mov r10b, %s [rdi]\n", d->byte_ptr);
    strbuf_push_fmt(out, "    mov %s [r8 + r9], r10b\n", d->byte_ptr);
    strbuf_push_cstr(out, "    inc rdi\n    inc r9\n    inc rax\n    dec rsi\n    jmp cz_fmt_cp_loop\n");
    strbuf_push_cstr(out, "cz_fmt_cp_done:\n");
    strbuf_push_cstr(out, d->is_gas ? "    mov qword ptr [rip + cz_fmt_pos], r9\n"
                                    : "    mov qword [rel cz_fmt_pos], r9\n");
    strbuf_push_cstr(out, "    ret\n\n");

    /* cz_rt_fmt_append_int(rdi = value, rsi = mode [0=u64, 1=i64, 2=bool]) -> rax = copied */
    strbuf_push_cstr(out, "cz_rt_fmt_append_int:\n");
    strbuf_push_cstr(out, "    cmp rsi, 2\n    jne cz_fmt_num\n");
    strbuf_push_cstr(out, "    test rdi, rdi\n    jz cz_fmt_bool_f\n");
    emit_lea_rip(out, d, "rdi", "cz_rt_true");
    strbuf_push_cstr(out, "    mov esi, 4\n    jmp cz_rt_fmt_append_str\n");
    strbuf_push_cstr(out, "cz_fmt_bool_f:\n");
    emit_lea_rip(out, d, "rdi", "cz_rt_false");
    strbuf_push_cstr(out, "    mov esi, 5\n    jmp cz_rt_fmt_append_str\n");
    strbuf_push_cstr(out, "cz_fmt_num:\n    sub rsp, 40\n    xor r11d, r11d\n");
    strbuf_push_cstr(out, "    cmp rsi, 1\n    jne cz_fmt_unsigned\n");
    strbuf_push_cstr(out, "    test rdi, rdi\n    jns cz_fmt_unsigned\n");
    strbuf_push_cstr(out, "    mov r11d, 1\n    neg rdi\n");
    strbuf_push_cstr(out, "cz_fmt_unsigned:\n    lea r9, [rsp + 32]\n    mov rax, rdi\n    mov r10d, 10\n");
    strbuf_push_cstr(out, "    test rax, rax\n    jnz cz_fmt_dig_loop\n    dec r9\n");
    strbuf_push_fmt(out, "    mov %s [r9], 48\n    jmp cz_fmt_sign\n", d->byte_ptr);
    strbuf_push_cstr(out, "cz_fmt_dig_loop:\n    test rax, rax\n    jz cz_fmt_sign\n");
    strbuf_push_cstr(out, "    xor edx, edx\n    div r10\n    add dl, 48\n    dec r9\n");
    strbuf_push_fmt(out, "    mov %s [r9], dl\n    jmp cz_fmt_dig_loop\n", d->byte_ptr);
    strbuf_push_cstr(out, "cz_fmt_sign:\n    test r11d, r11d\n    jz cz_fmt_emit_num\n    dec r9\n");
    strbuf_push_fmt(out, "    mov %s [r9], 45\n", d->byte_ptr);
    strbuf_push_cstr(out, "cz_fmt_emit_num:\n    mov rdi, r9\n    lea rsi, [rsp + 32]\n    sub rsi, r9\n");
    strbuf_push_cstr(out, "    call cz_rt_fmt_append_str\n    add rsp, 40\n    ret\n\n");

    strbuf_push_cstr(out, "cz_rt_fmt_finish:\n");
    emit_lea_rip(out, d, "r8", "cz_fmt_buf");
    strbuf_push_cstr(out, d->is_gas ? "    mov r9, qword ptr [rip + cz_fmt_pos]\n"
                                    : "    mov r9, qword [rel cz_fmt_pos]\n");
    strbuf_push_cstr(out, "    cmp r9, 16383\n    ja cz_fmt_fin_done\n");
    strbuf_push_fmt(out, "    mov %s [r8 + r9], 0\n", d->byte_ptr);
    strbuf_push_cstr(out, "    inc r9\n");
    strbuf_push_cstr(out, d->is_gas ? "    mov qword ptr [rip + cz_fmt_pos], r9\n"
                                    : "    mov qword [rel cz_fmt_pos], r9\n");
    strbuf_push_cstr(out, "cz_fmt_fin_done:\n    ret\n\n");
}

/* Classify a call's arguments into SysV GPR/XMM/stack slots. */
typedef struct SysvArgLoc {
    bool is_xmm;
    bool on_stack;
    uint32_t idx;      /* register index (0..5 GPR / 0..7 XMM) or stack word index */
} SysvArgLoc;

static uint32_t classify_sysv_args(
    const IrFunc *fn,
    const IrInstr *ins,
    bool has_sret,
    SysvArgLoc *locs
) {
    uint32_t gpr = has_sret ? 1u : 0u;
    uint32_t xmm = 0u;
    uint32_t stk = 0u;
    for (uint32_t i = 0; i < ins->arg_count; i++) {
        const Type *ty = fn->slots[ins->args[i]].type;
        if (type_needs_indirect_abi(ty)) {
            /* Pass large aggregates & Cz str/slice via pointer for simple uniform ABI inside Cz. */
            if (gpr < 6u) { locs[i].is_xmm = false; locs[i].on_stack = false; locs[i].idx = gpr++; }
            else          { locs[i].is_xmm = false; locs[i].on_stack = true;  locs[i].idx = stk++; }
        } else if (type_is_float(ty)) {
            if (xmm < 8u) { locs[i].is_xmm = true;  locs[i].on_stack = false; locs[i].idx = xmm++; }
            else          { locs[i].is_xmm = true;  locs[i].on_stack = true;  locs[i].idx = stk++; }
        } else {
            if (gpr < 6u) { locs[i].is_xmm = false; locs[i].on_stack = false; locs[i].idx = gpr++; }
            else          { locs[i].is_xmm = false; locs[i].on_stack = true;  locs[i].idx = stk++; }
        }
    }
    return stk;
}

static void emit_load_slot_lnx(
    StrBuf *out,
    const LinuxDialect *d,
    const char *reg64,
    const IrFunc *fn,
    const size_t *offsets,
    const RegAllocResult *ra,
    int32_t slot_id
) {
    int8_t preg = (ra && ra->slot_reg) ? ra->slot_reg[slot_id] : -1;
    if (preg >= 0) {
        const char *p64 = regalloc_phys_name64(preg);
        if (strcmp(reg64, p64) != 0) strbuf_push_fmt(out, "    mov %s, %s\n", reg64, p64);
        return;
    }
    emit_load_reg(out, d, reg64, fn->slots[slot_id].type, offsets[slot_id]);
}

static void emit_store_slot_rax_lnx(
    StrBuf *out,
    const LinuxDialect *d,
    const IrFunc *fn,
    const size_t *offsets,
    const RegAllocResult *ra,
    int32_t slot_id
) {
    int8_t preg = (ra && ra->slot_reg) ? ra->slot_reg[slot_id] : -1;
    if (preg >= 0) {
        strbuf_push_fmt(out, "    mov %s, rax\n", regalloc_phys_name64(preg));
        return;
    }
    emit_store_rax(out, d, fn->slots[slot_id].type, offsets[slot_id]);
}

static bool emit_linux_function(
    StrBuf *out,
    const IrModule *mod,
    uint32_t fn_idx,
    const LinuxDialect *d,
    int opt_level
) {
    const IrFunc *fn = &mod->funcs[fn_idx];
    bool has_sret = type_needs_indirect_abi(fn->ret_type);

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
    size_t local_bytes = saved_regs_bytes; /* keep [rbp - 8 .. saved_regs_bytes] exclusively for pushed regs */
    size_t sret_off = 0;
    if (has_sret) {
        local_bytes = align_up(local_bytes, 8u) + 8u;
        sret_off = local_bytes;
    }
    for (uint32_t i = 0; i < fn->slot_count; i++) {
        if (ra && ra->slot_reg && ra->slot_reg[i] >= 0) {
            offsets[i] = 0;
            continue;
        }
        uint32_t sz = type_slot_size(fn->slots[i].type);
        uint32_t al = type_slot_align(fn->slots[i].type);
        local_bytes = align_up(local_bytes, al);
        local_bytes += sz;
        offsets[i] = local_bytes;
    }

    /* Compute max outgoing stack arguments (SysV has no 32B shadow space). */
    uint32_t max_stk_args = 0u;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if ((ins->op == IR_CALL || ins->op == IR_EXTERN_CALL) && ins->arg_count > 0) {
            SysvArgLoc *tmp = (SysvArgLoc *)calloc(ins->arg_count, sizeof(SysvArgLoc));
            if (tmp) {
                uint32_t stk = classify_sysv_args(fn, ins, type_needs_indirect_abi(ins->type), tmp);
                if (stk > max_stk_args) max_stk_args = stk;
                free(tmp);
            }
        }
    }
    size_t out_area = align_up((size_t)max_stk_args * 8u, 16u);
    size_t total_frame = align_up(local_bytes + out_area, 16u);
    size_t frame_size = total_frame - saved_regs_bytes;

    if (fn->is_event) strbuf_push_fmt(out, "cz_ev_%u:\n", fn_idx);
    else              strbuf_push_fmt(out, "cz_fn_%.*s:\n", (int)fn->name.len, fn->name.data);
    strbuf_push_cstr(out, "    push rbp\n    mov rbp, rsp\n");
    if (ra) {
        for (uint32_t r = 0; r < CZ_REGALLOC_X64_REGS; r++) {
            if (ra->used_reg[r]) strbuf_push_fmt(out, "    push %s\n", regalloc_phys_name64((int8_t)r));
        }
    }
    if (frame_size > 0) strbuf_push_fmt(out, "    sub rsp, %zu\n", frame_size);

    if (has_sret) {
        strbuf_push_fmt(out, "    mov %s [rbp - %zu], rdi\n", d->qword_ptr, sret_off);
    }

    /* Spill incoming SysV parameters into home slots. */
    uint32_t in_gpr = has_sret ? 1u : 0u;
    uint32_t in_xmm = 0u;
    uint32_t in_stk = 0u;
    for (uint32_t i = 0; i < fn->slot_count; i++) {
        const IrSlot *slot = &fn->slots[i];
        if (!slot->is_param) continue;
        size_t off = offsets[slot->id];
        if (type_needs_indirect_abi(slot->type)) {
            if (in_gpr < 6u) strbuf_push_fmt(out, "    mov r11, %s\n", sysv_gpr64(in_gpr++));
            else             strbuf_push_fmt(out, "    mov r11, %s [rbp + %u]\n", d->qword_ptr, 16u + 8u * (in_stk++));
            strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", off);
            emit_copy_mem(out, d, "rax", "r11", type_slot_size(slot->type));
        } else if (type_is_float(slot->type)) {
            if (in_xmm < 8u) {
                emit_store_xmm(out, d, sysv_xmm(in_xmm++), slot->type, off);
            } else {
                strbuf_push_fmt(out, "    mov rax, %s [rbp + %u]\n", d->qword_ptr, 16u + 8u * (in_stk++));
                emit_store_rax(out, d, slot->type, off);
            }
        } else {
            uint32_t sz = type_slot_size(slot->type);
            if (in_gpr < 6u) {
                uint32_t gi = in_gpr++;
                if (sz == 1u)      strbuf_push_fmt(out, "    mov %s [rbp - %zu], %s\n", d->byte_ptr, off, sysv_gpr8(gi));
                else if (sz == 2u) strbuf_push_fmt(out, "    mov %s [rbp - %zu], %s\n", d->word_ptr, off, sysv_gpr16(gi));
                else if (sz == 4u) strbuf_push_fmt(out, "    mov %s [rbp - %zu], %s\n", d->dword_ptr, off, sysv_gpr32(gi));
                else               strbuf_push_fmt(out, "    mov %s [rbp - %zu], %s\n", d->qword_ptr, off, sysv_gpr64(gi));
            } else {
                strbuf_push_fmt(out, "    mov rax, %s [rbp + %u]\n", d->qword_ptr, 16u + 8u * (in_stk++));
                emit_store_rax(out, d, slot->type, off);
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
                strbuf_push_fmt(out, "    jmp cz_L%u_%u\n", fn_idx, ins->label_id);
                break;
            case IR_JMP_IF:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                strbuf_push_fmt(out, "    test rax, rax\n    jnz cz_L%u_%u\n", fn_idx, ins->label_id);
                break;
            case IR_JMP_UNLESS:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                strbuf_push_fmt(out, "    test rax, rax\n    jz cz_L%u_%u\n", fn_idx, ins->label_id);
                break;
            case IR_CONST_INT:
            case IR_CONST_BOOL:
            case IR_CONST_FLOAT:
                strbuf_push_fmt(out, "    mov rax, %llu\n", (unsigned long long)ins->imm_u64);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_CONST_NULL:
                strbuf_push_cstr(out, "    xor eax, eax\n");
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_CONST_STR: {
                const IrString *s = &mod->strings[ins->str_id];
                char lbl[32];
                snprintf(lbl, sizeof(lbl), "cz_str_%u", s->id);
                size_t dst_off = offsets[ins->dst];
                emit_lea_rip(out, d, "rax", lbl);
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off);
                strbuf_push_fmt(out, "    mov rax, %zu\n", s->data.len);
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off - 8u);
                break;
            }
            case IR_ZERO_MEM:
                strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->dst]);
                emit_zero_mem(out, d, "rax", (uint32_t)ins->imm_u64);
                break;
            case IR_COPY:
                if (type_is_aggregate(ins->type)) {
                    strbuf_push_fmt(out, "    lea rcx, [rbp - %zu]\n", offsets[ins->a]);
                    strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->dst]);
                    emit_copy_mem(out, d, "rax", "rcx", type_slot_size(ins->type));
                } else {
                    emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                    emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                }
                break;
            case IR_ADDR_OF:
                strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->a]);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_FIELD_PTR:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                if (ins->imm_u64 > 0) strbuf_push_fmt(out, "    add rax, %llu\n", (unsigned long long)ins->imm_u64);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_INDEX_PTR:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->b);
                strbuf_push_fmt(out, "    imul rax, %llu\n", (unsigned long long)ins->imm_u64);
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->a);
                strbuf_push_cstr(out, "    add rax, rcx\n");
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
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
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->a);
                emit_load_scalar_addr(out, d, "rax", ins->type, "rcx");
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_ATOMIC_STORE:
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->a);
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->b);
                strbuf_push_fmt(out, "    xchg %s [rcx], %s\n",
                                (ins->src_type && ins->src_type->size == 8u) ? d->qword_ptr : d->dword_ptr,
                                (ins->src_type && ins->src_type->size == 8u) ? "rax" : "eax");
                break;
            case IR_ATOMIC_FAA:
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->a);
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->b);
                strbuf_push_fmt(out, "    lock xadd %s [rcx], %s\n",
                                (ins->type && ins->type->size == 8u) ? d->qword_ptr : d->dword_ptr,
                                (ins->type && ins->type->size == 8u) ? "rax" : "eax");
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_ATOMIC_CAS:
                emit_load_slot_lnx(out, d, "r10", fn, offsets, ra, ins->a);
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->args[0]);
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->b);
                strbuf_push_fmt(out, "    lock cmpxchg %s [r10], %s\n",
                                (ins->type && ins->type->size == 8u) ? d->qword_ptr : d->dword_ptr,
                                (ins->type && ins->type->size == 8u) ? "rcx" : "ecx");
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_LOAD:
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->a);
                if (type_is_aggregate(ins->type)) {
                    strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->dst]);
                    emit_copy_mem(out, d, "rax", "rcx", type_slot_size(ins->type));
                } else {
                    emit_load_scalar_addr(out, d, "rax", ins->type, "rcx");
                    emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                }
                break;
            case IR_STORE:
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->a);
                if (type_is_aggregate(ins->src_type)) {
                    strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", offsets[ins->b]);
                    emit_copy_mem(out, d, "rcx", "rax", type_slot_size(ins->src_type));
                } else {
                    emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->b);
                    emit_store_rax_addr(out, d, ins->src_type, "rcx");
                }
                break;
            case IR_STR_PTR:
                strbuf_push_fmt(out, "    mov rax, %s [rbp - %zu]\n", d->qword_ptr, offsets[ins->a]);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_STR_LEN:
                strbuf_push_fmt(out, "    mov rax, %s [rbp - %zu]\n", d->qword_ptr, offsets[ins->a] - 8u);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_CAST:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_ITOF:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                strbuf_push_cstr(out, (ins->type->kind == TY_F32) ? "    cvtsi2ss xmm0, rax\n" : "    cvtsi2sd xmm0, rax\n");
                emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                break;
            case IR_FTOI:
                emit_load_xmm(out, d, "xmm0", ins->src_type, offsets[ins->a]);
                strbuf_push_cstr(out, (ins->src_type->kind == TY_F32) ? "    cvttss2si rax, xmm0\n" : "    cvttsd2si rax, xmm0\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_FCAST:
                emit_load_xmm(out, d, "xmm0", ins->src_type, offsets[ins->a]);
                if (ins->src_type->kind == TY_F32 && ins->type->kind == TY_F64) strbuf_push_cstr(out, "    cvtss2sd xmm0, xmm0\n");
                else if (ins->src_type->kind == TY_F64 && ins->type->kind == TY_F32) strbuf_push_cstr(out, "    cvtsd2ss xmm0, xmm0\n");
                emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                break;
            case IR_NEG:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                strbuf_push_cstr(out, "    neg rax\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_NOT:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                if (ins->type && ins->type->kind == TY_BOOL) strbuf_push_cstr(out, "    xor eax, 1\n");
                else { strbuf_push_cstr(out, "    not rax\n"); emit_narrow_rax(out, ins->type); }
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->b);
                if (ins->op == IR_ADD)      strbuf_push_cstr(out, "    add rax, rcx\n");
                else if (ins->op == IR_SUB) strbuf_push_cstr(out, "    sub rax, rcx\n");
                else if (ins->op == IR_MUL) strbuf_push_cstr(out, "    imul rax, rcx\n");
                else if (ins->op == IR_AND) strbuf_push_cstr(out, "    and rax, rcx\n");
                else if (ins->op == IR_OR)  strbuf_push_cstr(out, "    or rax, rcx\n");
                else                        strbuf_push_cstr(out, "    xor rax, rcx\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_DIV: case IR_MOD:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->b);
                if (ins->type && ins->type->is_signed) strbuf_push_cstr(out, "    cqo\n    idiv rcx\n");
                else                                   strbuf_push_cstr(out, "    xor rdx, rdx\n    div rcx\n");
                if (ins->op == IR_MOD) strbuf_push_cstr(out, "    mov rax, rdx\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_SHL: case IR_SHR:
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->b);
                if (ins->op == IR_SHL)                       strbuf_push_cstr(out, "    shl rax, cl\n");
                else if (ins->type && ins->type->is_signed)  strbuf_push_cstr(out, "    sar rax, cl\n");
                else                                         strbuf_push_cstr(out, "    shr rax, cl\n");
                emit_narrow_rax(out, ins->type);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_FNEG:
                emit_load_xmm(out, d, "xmm1", ins->type, offsets[ins->a]);
                strbuf_push_cstr(out, "    xorpd xmm0, xmm0\n");
                strbuf_push_cstr(out, (ins->type->kind == TY_F32) ? "    subss xmm0, xmm1\n" : "    subsd xmm0, xmm1\n");
                emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                break;
            case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: {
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
            case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
            case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                emit_load_slot_lnx(out, d, "rcx", fn, offsets, ra, ins->b);
                bool is_signed = ins->src_type ? ins->src_type->is_signed : false;
                strbuf_push_fmt(out, "    cmp rax, rcx\n    set%s al\n    movzx eax, al\n", cmp_cc(ins->op, is_signed));
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            }
            case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
            case IR_FCMP_LE: case IR_FCMP_GT: case IR_FCMP_GE: {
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
                strbuf_push_fmt(out, "    set%s al\n    movzx eax, al\n", cc);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            }
            case IR_CALL:
            case IR_CALL_IND:
            case IR_EXTERN_CALL: {
                bool call_sret = type_needs_indirect_abi(ins->type);
                SysvArgLoc *locs = ins->arg_count ? (SysvArgLoc *)calloc(ins->arg_count, sizeof(SysvArgLoc)) : NULL;
                if (locs) classify_sysv_args(fn, ins, call_sret, locs);
                if (call_sret && ins->dst >= 0) {
                    strbuf_push_fmt(out, "    lea rdi, [rbp - %zu]\n", offsets[ins->dst]);
                }
                for (uint32_t a = 0; a < ins->arg_count; a++) {
                    const IrSlot *arg = &fn->slots[ins->args[a]];
                    size_t off = offsets[arg->id];
                    if (type_needs_indirect_abi(arg->type)) {
                        if (!locs[a].on_stack) strbuf_push_fmt(out, "    lea %s, [rbp - %zu]\n", sysv_gpr64(locs[a].idx), off);
                        else {
                            strbuf_push_fmt(out, "    lea rax, [rbp - %zu]\n", off);
                            strbuf_push_fmt(out, "    mov %s [rsp + %u], rax\n", d->qword_ptr, locs[a].idx * 8u);
                        }
                    } else if (type_is_float(arg->type)) {
                        if (!locs[a].on_stack) emit_load_xmm(out, d, sysv_xmm(locs[a].idx), arg->type, off);
                        else {
                            emit_load_xmm(out, d, "xmm0", arg->type, off);
                            if (arg->type->kind == TY_F32) strbuf_push_fmt(out, "    movss %s [rsp + %u], xmm0\n", d->dword_ptr, locs[a].idx * 8u);
                            else                           strbuf_push_fmt(out, "    movsd %s [rsp + %u], xmm0\n", d->qword_ptr, locs[a].idx * 8u);
                        }
                    } else {
                        emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, arg->id);
                        if (!locs[a].on_stack) strbuf_push_fmt(out, "    mov %s, rax\n", sysv_gpr64(locs[a].idx));
                        else                   strbuf_push_fmt(out, "    mov %s [rsp + %u], rax\n", d->qword_ptr, locs[a].idx * 8u);
                    }
                }
                free(locs);
                if (ins->op == IR_CALL) {
                    const IrFunc *callee = &mod->funcs[ins->sym_index];
                    strbuf_push_fmt(out, "    call cz_fn_%.*s\n", (int)callee->name.len, callee->name.data);
                } else if (ins->op == IR_CALL_IND) {
                    emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                    strbuf_push_cstr(out, "    call rax\n");
                } else {
                    const IrExtern *ext = &mod->externs[ins->sym_index];
                    strbuf_push_fmt(out, "    call %.*s\n", (int)ext->sym_name.len, ext->sym_name.data);
                }
                if (ins->dst >= 0 && !call_sret) {
                    if (type_is_float(ins->type)) emit_store_xmm(out, d, "xmm0", ins->type, offsets[ins->dst]);
                    else { emit_narrow_rax(out, ins->type); emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst); }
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
                strbuf_push_fmt(out, "    mov rdi, %s [rbp - %zu]\n", d->qword_ptr, src_off);
                strbuf_push_fmt(out, "    mov rsi, %s [rbp - %zu]\n", d->qword_ptr, src_off - 8u);
                strbuf_push_cstr(out, "    call cz_rt_fmt_append_str\n");
                strbuf_push_fmt(out, "    add %s [rbp - %zu], rax\n", d->qword_ptr, dst_off - 8u);
                break;
            }
            case IR_FMT_APPEND_INT: {
                size_t dst_off = offsets[ins->dst];
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                strbuf_push_cstr(out, "    mov rdi, rax\n");
                int mode = 0;
                if (ins->src_type && ins->src_type->kind == TY_BOOL) mode = 2;
                else if (ins->src_type && ins->src_type->is_signed)  mode = 1;
                strbuf_push_fmt(out, "    mov esi, %d\n    call cz_rt_fmt_append_int\n", mode);
                strbuf_push_fmt(out, "    add %s [rbp - %zu], rax\n", d->qword_ptr, dst_off - 8u);
                break;
            }
            case IR_FMT_FINISH:
                strbuf_push_cstr(out, "    call cz_rt_fmt_finish\n");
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
                if (d->is_gas) strbuf_push_fmt(out, "    lea rcx, [rip + cz_state_%u]\n", ins->sym_index);
                else           strbuf_push_fmt(out, "    lea rcx, [rel cz_state_%u]\n", ins->sym_index);
                emit_load_scalar_addr(out, d, "rax", ins->type, "rcx");
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_STORE_GLOBAL:
                if (d->is_gas) strbuf_push_fmt(out, "    lea rcx, [rip + cz_state_%u]\n", ins->sym_index);
                else           strbuf_push_fmt(out, "    lea rcx, [rel cz_state_%u]\n", ins->sym_index);
                emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                emit_store_rax_addr(out, d, ins->src_type, "rcx");
                break;

            case IR_ADDR_GLOBAL:
                if (d->is_gas) strbuf_push_fmt(out, "    lea rax, [rip + cz_state_%u]\n", ins->sym_index);
                else           strbuf_push_fmt(out, "    lea rax, [rel cz_state_%u]\n", ins->sym_index);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            case IR_ADDR_FN: {
                const IrFunc *tf = &mod->funcs[ins->sym_index];
                if (d->is_gas) strbuf_push_fmt(out, "    lea rax, [rip + cz_fn_%.*s]\n", (int)tf->name.len, tf->name.data);
                else           strbuf_push_fmt(out, "    lea rax, [rel cz_fn_%.*s]\n", (int)tf->name.len, tf->name.data);
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;
            }

            case IR_UI_SET_TEXT: {
                size_t s_off = offsets[ins->a];
                strbuf_push_fmt(out, "    mov edi, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_fmt(out, "    mov rsi, %s [rbp - %zu]\n", d->qword_ptr, s_off);
                strbuf_push_fmt(out, "    mov rdx, %s [rbp - %zu]\n", d->qword_ptr, s_off - 8u);
                strbuf_push_cstr(out, "    call cz_ui_set_text\n");
                break;
            }

            case IR_UI_GET_TEXT: {
                size_t dst_off = offsets[ins->dst];
                strbuf_push_fmt(out, "    mov edi, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_get_text\n");
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off);
                strbuf_push_fmt(out, "    mov edi, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_get_text_len\n");
                strbuf_push_fmt(out, "    mov %s [rbp - %zu], rax\n", d->qword_ptr, dst_off - 8u);
                break;
            }

            case IR_UI_SET_VALUE:
                emit_load_slot_lnx(out, d, "rsi", fn, offsets, ra, ins->a);
                strbuf_push_fmt(out, "    mov edi, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_set_value\n");
                break;

            case IR_UI_GET_VALUE:
                strbuf_push_fmt(out, "    mov edi, %llu\n", (unsigned long long)ins->imm_u64);
                strbuf_push_cstr(out, "    call cz_ui_get_value\n");
                emit_store_slot_rax_lnx(out, d, fn, offsets, ra, ins->dst);
                break;

            case IR_UI_MARK_DIRTY:
                strbuf_push_fmt(out, "    mov edi, %llu\n", (unsigned long long)ins->imm_u64);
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
                        emit_load_slot_lnx(out, d, "rax", fn, offsets, ra, ins->a);
                    }
                }
                strbuf_push_fmt(out, "    jmp cz_epilogue_%u\n", fn_idx);
                break;
        }
    }

    strbuf_push_fmt(out, "cz_epilogue_%u:\n", fn_idx);
    if (frame_size > 0) strbuf_push_fmt(out, "    add rsp, %zu\n", frame_size);
    if (ra) {
        for (int32_t r = (int32_t)CZ_REGALLOC_X64_REGS - 1; r >= 0; r--) {
            if (ra->used_reg[r]) strbuf_push_fmt(out, "    pop %s\n", regalloc_phys_name64((int8_t)r));
        }
    }
    strbuf_push_cstr(out, "    pop rbp\n    ret\n\n");
    regalloc_destroy(&ra_storage);
    free(offsets);
    return true;
}

typedef struct LnxFlatUiNode {
    int32_t kind, parent_idx, widget_id, padding, gap, font_size, font_bold;
    uint32_t color_rgb;
    StrView text;
} LnxFlatUiNode;

static void lnx_flatten_czi(const CziNode *n, int32_t parent_idx, LnxFlatUiNode **arr, size_t *count, size_t *cap) {
    LnxFlatUiNode f;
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
        LnxFlatUiNode *grown = (LnxFlatUiNode *)realloc(*arr, nc * sizeof(LnxFlatUiNode));
        if (!grown) return;
        *arr = grown; *cap = nc;
    }
    int32_t my_idx = (int32_t)(*count);
    (*arr)[(*count)++] = f;
    for (size_t i = 0; i < n->child_count; i++) lnx_flatten_czi(n->children[i], my_idx, arr, count, cap);
}

static void lnx_emit_bytes_label(StrBuf *out, const LinuxDialect *d, const char *label, StrView text) {
    strbuf_push_fmt(out, "%s:", label);
    size_t total = text.len + 1u;
    for (size_t b = 0; b < total; b++) {
        if (b % 16u == 0u) strbuf_push_fmt(out, b == 0u ? " %s " : "\n    %s ", d->dir_byte);
        else               strbuf_push_cstr(out, ", ");
        strbuf_push_fmt(out, "%u", (b < text.len) ? (unsigned)(unsigned char)text.data[b] : 0u);
    }
    strbuf_push_char(out, '\n');
}

static void emit_linux_ui_descriptors(StrBuf *out, const IrModule *mod, const LinuxDialect *d) {
    if (!mod->ui_doc || mod->ui_doc->decl_count == 0) return;
    const CziDecl *win = NULL;
    for (size_t i = 0; i < mod->ui_doc->decl_count; i++) {
        if (!mod->ui_doc->decls[i]->is_component) { win = mod->ui_doc->decls[i]; break; }
    }
    if (!win) return;
    LnxFlatUiNode *nodes = NULL;
    size_t ncount = 0, ncap = 0;
    for (size_t c = 0; c < win->child_count; c++) lnx_flatten_czi(win->children[c], -1, &nodes, &ncount, &ncap);
    const CziProp *tp = czi_find_prop(win->props, win->prop_count, "title");
    const CziProp *wp = czi_find_prop(win->props, win->prop_count, "width");
    const CziProp *hp = czi_find_prop(win->props, win->prop_count, "height");
    const CziProp *th = czi_find_prop(win->props, win->prop_count, "theme");
    StrView title = (tp && tp->kind == CZI_VAL_STRING) ? tp->str_val : win->name;
    int32_t width = (wp && wp->kind == CZI_VAL_INT) ? (int32_t)wp->int_val : 400;
    int32_t height = (hp && hp->kind == CZI_VAL_INT) ? (int32_t)hp->int_val : 260;
    int32_t dark = (th && str_eq_cstr(th->str_val, "light")) ? 0 : 1;
    const char *d32 = d->is_gas ? ".long" : "dd";
    const char *d64 = d->dir_quad;

    strbuf_push_cstr(out, d->sec_rodata);
    lnx_emit_bytes_label(out, d, "cz_ui_title_0", title);
    for (size_t i = 0; i < ncount; i++) {
        if (nodes[i].text.len > 0) {
            char lbl[32];
            snprintf(lbl, sizeof(lbl), "cz_ui_txt_%zu", i);
            lnx_emit_bytes_label(out, d, lbl, nodes[i].text);
        }
    }
    strbuf_push_char(out, '\n');

    strbuf_push_cstr(out, d->sec_data);
    strbuf_push_cstr(out, d->dir_align8);
    strbuf_push_cstr(out, "cz_ui_nodes_0:\n");
    for (size_t i = 0; i < ncount; i++) {
        const LnxFlatUiNode *fn = &nodes[i];
        int32_t click_idx = -1;
        if (fn->widget_id >= 0) {
            for (uint32_t fi = 0; fi < mod->func_count; fi++) {
                if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == fn->widget_id) {
                    click_idx = (int32_t)fi;
                    break;
                }
            }
        }
        strbuf_push_fmt(out, "    %s %d, %d, %d, %d, %d, %d, %d, %u\n",
                        d32, fn->kind, fn->parent_idx, fn->widget_id, fn->padding,
                        fn->gap, fn->font_size, fn->font_bold, fn->color_rgb);
        if (fn->text.len > 0) strbuf_push_fmt(out, "    %s cz_ui_txt_%zu\n", d64, i);
        else                  strbuf_push_fmt(out, "    %s 0\n", d64);
        if (click_idx >= 0)   strbuf_push_fmt(out, "    %s cz_ev_%d\n", d64, click_idx);
        else                  strbuf_push_fmt(out, "    %s 0\n", d64);
    }
    int32_t load_idx = -1;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == -1) { load_idx = (int32_t)fi; break; }
    }
    strbuf_push_cstr(out, "cz_ui_win_0:\n");
    strbuf_push_fmt(out, "    %s cz_ui_title_0\n", d64);
    strbuf_push_fmt(out, "    %s %d, %d, %d, 0\n", d32, width, height, dark);
    if (load_idx >= 0) strbuf_push_fmt(out, "    %s cz_ev_%d\n", d64, load_idx);
    else               strbuf_push_fmt(out, "    %s 0\n", d64);
    if (ncount > 0)    strbuf_push_fmt(out, "    %s cz_ui_nodes_0\n", d64);
    else               strbuf_push_fmt(out, "    %s 0\n", d64);
    strbuf_push_fmt(out, "    %s %zu, 0\n\n", d32, ncount);
    free(nodes);
}

bool emit_x64_linux(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags) {
    (void)diags;
    if (!mod || !opts || !out_asm) return false;

    LinuxDialect d = get_linux_dialect(opts->dialect);
    strbuf_push_cstr(out_asm, "# Generated by Cz-lang v2.0 (linux-x64, SysV AMD64 ABI, ELF64, zero-CRT)\n");
    if (d.is_gas) {
        strbuf_push_cstr(out_asm, ".intel_syntax noprefix\n\n");
    } else {
        strbuf_push_cstr(out_asm, "bits 64\ndefault rel\n\n");
    }

    for (uint32_t i = 0; i < mod->extern_count; i++) {
        const IrExtern *ex = &mod->externs[i];
        /* Skip Windows-only ExitProcess stub injected by IR for Win64 _start. */
        if (str_eq_cstr(ex->sym_name, "ExitProcess")) continue;
        if (d.is_gas) strbuf_push_fmt(out_asm, ".extern %.*s\n", (int)ex->sym_name.len, ex->sym_name.data);
        else          strbuf_push_fmt(out_asm, "extern %.*s\n", (int)ex->sym_name.len, ex->sym_name.data);
    }
    if (mod->ui_doc != NULL) {
        const char *ext_kw = d.is_gas ? ".extern" : "extern";
        strbuf_push_fmt(out_asm, "%s cz_ui_run\n%s cz_ui_set_text\n%s cz_ui_get_text\n%s cz_ui_get_text_len\n%s cz_ui_set_value\n%s cz_ui_get_value\n%s cz_ui_set_timer\n%s cz_ui_mark_dirty\n",
                        ext_kw, ext_kw, ext_kw, ext_kw, ext_kw, ext_kw, ext_kw, ext_kw);
    }
    strbuf_push_char(out_asm, '\n');

    emit_string_pool(out_asm, mod, &d);
    if (mod->global_count > 0) {
        strbuf_push_cstr(out_asm, d.sec_data);
        strbuf_push_cstr(out_asm, d.dir_align8);
        for (uint32_t g = 0; g < mod->global_count; g++) {
            strbuf_push_fmt(out_asm, "cz_state_%u: %s %llu\n", mod->globals[g].id, d.dir_quad,
                            (unsigned long long)mod->globals[g].init_u64);
        }
        strbuf_push_char(out_asm, '\n');
    }
    if (mod->ui_doc != NULL) emit_linux_ui_descriptors(out_asm, mod, &d);
    if (mod->needs_fmt_rt) emit_fmt_runtime_linux(out_asm, &d);
    else                   strbuf_push_cstr(out_asm, d.sec_text);

    for (uint32_t i = 0; i < mod->func_count; i++) {
        if (!emit_linux_function(out_asm, mod, i, &d, opts->opt_level)) return false;
    }

    if (mod->ui_doc != NULL) {
        strbuf_push_fmt(out_asm, "%s _start\n_start:\n", d.dir_global);
        strbuf_push_cstr(out_asm, "    xor ebp, ebp\n    and rsp, -16\n");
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
                if (d.is_gas) strbuf_push_fmt(out_asm, "    lea rdi, [rip + cz_ev_%u]\n", fi);
                else          strbuf_push_fmt(out_asm, "    lea rdi, [rel cz_ev_%u]\n", fi);
                strbuf_push_fmt(out_asm, "    mov esi, %d\n    call cz_ui_set_timer\n", tick_ms);
                break;
            }
        }
        if (d.is_gas) strbuf_push_cstr(out_asm, "    lea rdi, [rip + cz_ui_win_0]\n");
        else          strbuf_push_cstr(out_asm, "    lea rdi, [rel cz_ui_win_0]\n");
        strbuf_push_cstr(out_asm, "    call cz_ui_run\n    mov edi, eax\n    mov eax, 60\n    syscall\n    ud2\n");
    } else if (mod->main_func_index >= 0) {
        const IrFunc *main_fn = &mod->funcs[mod->main_func_index];
        strbuf_push_fmt(out_asm, "%s _start\n_start:\n", d.dir_global);
        strbuf_push_cstr(out_asm, "    xor ebp, ebp\n");
        strbuf_push_cstr(out_asm, "    and rsp, -16\n");
        strbuf_push_fmt(out_asm, "    call cz_fn_%.*s\n", (int)main_fn->name.len, main_fn->name.data);
        if (!main_fn->ret_type || main_fn->ret_type->kind == TY_VOID) {
            strbuf_push_cstr(out_asm, "    xor edi, edi\n");
        } else {
            strbuf_push_cstr(out_asm, "    mov edi, eax\n");
        }
        /* Direct Linux x86-64 SYS_exit (60) — zero libc dependency. */
        strbuf_push_cstr(out_asm, "    mov eax, 60\n    syscall\n    ud2\n");
    }
    return true;
}
