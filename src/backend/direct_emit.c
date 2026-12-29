#include "direct_emit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Direct Machine-Code Executable Emitter (zero external assembler/linker).
 *   - direct_emit_pe64:      Windows PE64 console .exe with Import Table (IAT/ILT)
 *   - direct_emit_elf64_x64: Linux static ELF64 with inline syscall shims
 */

static bool db_reserve(DirectBin *b, size_t extra) {
    if (b->len + extra <= b->cap) return true;
    size_t nc = b->cap ? b->cap * 2u : 4096u;
    while (nc < b->len + extra) nc *= 2u;
    uint8_t *g = (uint8_t *)realloc(b->data, nc);
    if (!g) return false;
    b->data = g;
    b->cap = nc;
    return true;
}

static void db_u8(DirectBin *b, uint8_t v)   { if (db_reserve(b, 1)) b->data[b->len++] = v; }
static void db_u16(DirectBin *b, uint16_t v) { db_u8(b, (uint8_t)v); db_u8(b, (uint8_t)(v >> 8)); }
static void db_u32(DirectBin *b, uint32_t v) {
    db_u8(b, (uint8_t)v); db_u8(b, (uint8_t)(v >> 8));
    db_u8(b, (uint8_t)(v >> 16)); db_u8(b, (uint8_t)(v >> 24));
}
static void db_u64(DirectBin *b, uint64_t v) {
    db_u32(b, (uint32_t)v); db_u32(b, (uint32_t)(v >> 32));
}
static void db_bytes(DirectBin *b, const void *src, size_t n) {
    if (n == 0 || !db_reserve(b, n)) return;
    memcpy(b->data + b->len, src, n);
    b->len += n;
}
static void db_zeros(DirectBin *b, size_t n) {
    if (n == 0 || !db_reserve(b, n)) return;
    memset(b->data + b->len, 0, n);
    b->len += n;
}
static void db_pad_to(DirectBin *b, size_t align) {
    size_t rem = b->len % align;
    if (rem) db_zeros(b, align - rem);
}
static void patch_u32(DirectBin *b, size_t off, uint32_t v) {
    if (off + 4u > b->len) return;
    b->data[off + 0] = (uint8_t)v;
    b->data[off + 1] = (uint8_t)(v >> 8);
    b->data[off + 2] = (uint8_t)(v >> 16);
    b->data[off + 3] = (uint8_t)(v >> 24);
}
static void patch_i32(DirectBin *b, size_t off, int32_t v) { patch_u32(b, off, (uint32_t)v); }
static void patch_u64(DirectBin *b, size_t off, uint64_t v) {
    patch_u32(b, off, (uint32_t)v);
    patch_u32(b, off + 4u, (uint32_t)(v >> 32));
}

void direct_bin_destroy(DirectBin *bin) {
    if (!bin) return;
    free(bin->data);
    memset(bin, 0, sizeof(*bin));
}

static size_t align_up(size_t v, size_t a) {
    return a <= 1u ? v : ((v + a - 1u) & ~(a - 1u));
}

typedef enum FixKind {
    FIX_JMP_LABEL = 1,
    FIX_CALL_FN,
    FIX_CALL_EXTERN_IAT,
    FIX_CALL_SYSCALL,
    FIX_LEA_STR,
    FIX_CALL_FMT_BEGIN,
    FIX_CALL_FMT_STR,
    FIX_CALL_FMT_INT,
    FIX_CALL_FMT_FINISH
} FixKind;

typedef struct Fixup {
    FixKind kind;
    size_t patch_off;   /* offset of rel32 field in code buffer */
    size_t next_ip;     /* offset of next instruction in code buffer */
    uint32_t fn_idx;
    uint32_t target_id; /* label_id, callee fn_idx, extern_idx, or str_id */
} Fixup;

typedef struct FixList {
    Fixup *items;
    size_t count;
    size_t cap;
} FixList;

static void fix_push(FixList *fl, FixKind k, size_t patch_off, size_t next_ip, uint32_t fn_idx, uint32_t tid) {
    if (fl->count == fl->cap) {
        size_t nc = fl->cap ? fl->cap * 2u : 64u;
        Fixup *g = (Fixup *)realloc(fl->items, nc * sizeof(Fixup));
        if (!g) return;
        fl->items = g; fl->cap = nc;
    }
    fl->items[fl->count++] = (Fixup){ k, patch_off, next_ip, fn_idx, tid };
}

/* x86-64 micro-emitters (all operate on rbp-relative stack slots) */
static void em_mov_rax_imm64(DirectBin *c, uint64_t v) {
    if (v == 0) { db_u8(c, 0x31); db_u8(c, 0xC0); } /* xor eax, eax */
    else { db_u8(c, 0x48); db_u8(c, 0xB8); db_u64(c, v); }
}
static void em_mov_rcx_imm64(DirectBin *c, uint64_t v) {
    db_u8(c, 0x48); db_u8(c, 0xB9); db_u64(c, v);
}
static void em_lea_rax_rbp(DirectBin *c, size_t neg_off) {
    db_u8(c, 0x48); db_u8(c, 0x8D); db_u8(c, 0x85); db_u32(c, (uint32_t)(-(int32_t)neg_off));
}
static void em_lea_rcx_rbp(DirectBin *c, size_t neg_off) {
    db_u8(c, 0x48); db_u8(c, 0x8D); db_u8(c, 0x8D); db_u32(c, (uint32_t)(-(int32_t)neg_off));
}
static void em_load_rax_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    uint32_t sz = (t && t->size > 0) ? t->size : 8u;
    bool s = t && !type_is_float(t) && t->is_signed;
    int32_t d = -(int32_t)neg_off;
    if (sz == 1u) {
        if (s) { db_u8(c, 0x48); db_u8(c, 0x0F); db_u8(c, 0xBE); db_u8(c, 0x85); }
        else   { db_u8(c, 0x0F); db_u8(c, 0xB6); db_u8(c, 0x85); }
    } else if (sz == 2u) {
        if (s) { db_u8(c, 0x48); db_u8(c, 0x0F); db_u8(c, 0xBF); db_u8(c, 0x85); }
        else   { db_u8(c, 0x0F); db_u8(c, 0xB7); db_u8(c, 0x85); }
    } else if (sz == 4u) {
        if (s) { db_u8(c, 0x48); db_u8(c, 0x63); db_u8(c, 0x85); }
        else   { db_u8(c, 0x8B); db_u8(c, 0x85); }
    } else {
        db_u8(c, 0x48); db_u8(c, 0x8B); db_u8(c, 0x85);
    }
    db_u32(c, (uint32_t)d);
}
static void em_load_rcx_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    /* load into rax then mov rcx, rax (compact & zero edge-case bugs) */
    em_load_rax_rbp(c, t, neg_off);
    db_u8(c, 0x48); db_u8(c, 0x89); db_u8(c, 0xC1); /* mov rcx, rax */
}
static void em_store_rax_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    uint32_t sz = (t && t->size > 0) ? t->size : 8u;
    int32_t d = -(int32_t)neg_off;
    if (sz == 1u)      { db_u8(c, 0x88); db_u8(c, 0x85); }
    else if (sz == 2u) { db_u8(c, 0x66); db_u8(c, 0x89); db_u8(c, 0x85); }
    else if (sz == 4u) { db_u8(c, 0x89); db_u8(c, 0x85); }
    else               { db_u8(c, 0x48); db_u8(c, 0x89); db_u8(c, 0x85); }
    db_u32(c, (uint32_t)d);
}
static void em_load_rax_from_rcx(DirectBin *c, const Type *t) {
    uint32_t sz = (t && t->size > 0) ? t->size : 8u;
    bool s = t && !type_is_float(t) && t->is_signed;
    if (sz == 1u) {
        if (s) { db_u8(c, 0x48); db_u8(c, 0x0F); db_u8(c, 0xBE); db_u8(c, 0x01); }
        else   { db_u8(c, 0x0F); db_u8(c, 0xB6); db_u8(c, 0x01); }
    } else if (sz == 2u) {
        if (s) { db_u8(c, 0x48); db_u8(c, 0x0F); db_u8(c, 0xBF); db_u8(c, 0x01); }
        else   { db_u8(c, 0x0F); db_u8(c, 0xB7); db_u8(c, 0x01); }
    } else if (sz == 4u) {
        if (s) { db_u8(c, 0x48); db_u8(c, 0x63); db_u8(c, 0x01); }
        else   { db_u8(c, 0x8B); db_u8(c, 0x01); }
    } else {
        db_u8(c, 0x48); db_u8(c, 0x8B); db_u8(c, 0x01);
    }
}
static void em_store_rax_to_rcx(DirectBin *c, const Type *t) {
    uint32_t sz = (t && t->size > 0) ? t->size : 8u;
    if (sz == 1u)      { db_u8(c, 0x88); db_u8(c, 0x01); }
    else if (sz == 2u) { db_u8(c, 0x66); db_u8(c, 0x89); db_u8(c, 0x01); }
    else if (sz == 4u) { db_u8(c, 0x89); db_u8(c, 0x01); }
    else               { db_u8(c, 0x48); db_u8(c, 0x89); db_u8(c, 0x01); }
}
static void em_narrow_rax(DirectBin *c, const Type *t) {
    if (!t || type_is_aggregate(t) || type_is_float(t)) return;
    switch (t->kind) {
        case TY_BOOL:
            db_u8(c, 0x48); db_u8(c, 0x85); db_u8(c, 0xC0); /* test rax, rax */
            db_u8(c, 0x0F); db_u8(c, 0x95); db_u8(c, 0xC0); /* setne al */
            db_u8(c, 0x0F); db_u8(c, 0xB6); db_u8(c, 0xC0); /* movzx eax, al */
            break;
        case TY_I8:  db_u8(c, 0x48); db_u8(c, 0x0F); db_u8(c, 0xBE); db_u8(c, 0xC0); break;
        case TY_U8:  db_u8(c, 0x0F); db_u8(c, 0xB6); db_u8(c, 0xC0); break;
        case TY_I16: db_u8(c, 0x48); db_u8(c, 0x0F); db_u8(c, 0xBF); db_u8(c, 0xC0); break;
        case TY_U16: db_u8(c, 0x0F); db_u8(c, 0xB7); db_u8(c, 0xC0); break;
        case TY_I32: db_u8(c, 0x48); db_u8(c, 0x63); db_u8(c, 0xC0); break;
        case TY_U32: db_u8(c, 0x89); db_u8(c, 0xC0); break;
        default: break;
    }
}
static void em_copy_mem(DirectBin *c, size_t dst_off, size_t src_off, uint32_t sz) {
    /* rdi/rsi saved only if needed; use rax/rcx/r10 to avoid clobbering callee-saved regs */
    em_lea_rax_rbp(c, dst_off);
    db_u8(c, 0x49); db_u8(c, 0x89); db_u8(c, 0xC2); /* mov r10, rax */
    em_lea_rcx_rbp(c, src_off);
    uint32_t off = 0;
    while (off + 8u <= sz) {
        db_u8(c, 0x48); db_u8(c, 0x8B); db_u8(c, 0x81); db_u32(c, off); /* mov rax, [rcx+off] */
        db_u8(c, 0x49); db_u8(c, 0x89); db_u8(c, 0x82); db_u32(c, off); /* mov [r10+off], rax */
        off += 8u;
    }
    while (off < sz) {
        db_u8(c, 0x0F); db_u8(c, 0xB6); db_u8(c, 0x81); db_u32(c, off); /* movzx eax, byte [rcx+off] */
        db_u8(c, 0x41); db_u8(c, 0x88); db_u8(c, 0x82); db_u32(c, off); /* mov [r10+off], al */
        off++;
    }
}
static void em_copy_mem_ptrs_r10_rcx(DirectBin *c, uint32_t sz) {
    uint32_t off = 0;
    while (off + 8u <= sz) {
        db_u8(c, 0x48); db_u8(c, 0x8B); db_u8(c, 0x81); db_u32(c, off);
        db_u8(c, 0x49); db_u8(c, 0x89); db_u8(c, 0x82); db_u32(c, off);
        off += 8u;
    }
    while (off < sz) {
        db_u8(c, 0x0F); db_u8(c, 0xB6); db_u8(c, 0x81); db_u32(c, off);
        db_u8(c, 0x41); db_u8(c, 0x88); db_u8(c, 0x82); db_u32(c, off);
        off++;
    }
}

static void em_load_xmm0_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    bool f32 = (t && t->kind == TY_F32);
    db_u8(c, f32 ? 0xF3 : 0xF2); db_u8(c, 0x0F); db_u8(c, 0x10); db_u8(c, 0x85);
    db_u32(c, (uint32_t)(-(int32_t)neg_off));
}
static void em_load_xmm1_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    bool f32 = (t && t->kind == TY_F32);
    db_u8(c, f32 ? 0xF3 : 0xF2); db_u8(c, 0x0F); db_u8(c, 0x10); db_u8(c, 0x8D);
    db_u32(c, (uint32_t)(-(int32_t)neg_off));
}
static void em_store_xmm0_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    bool f32 = (t && t->kind == TY_F32);
    db_u8(c, f32 ? 0xF3 : 0xF2); db_u8(c, 0x0F); db_u8(c, 0x11); db_u8(c, 0x85);
    db_u32(c, (uint32_t)(-(int32_t)neg_off));
}

static bool validate_direct_ir(const IrModule *mod, DiagList *diags) {
    if (mod->ui_doc != NULL) {
        SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
        if (diags) diag_error(diags, 52, sp, str_view("", 0), "--direct belum mendukung UI *.czi (gunakan backend default)");
        return false;
    }
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            IrOp op = fn->instrs[i].op;
            if (op == IR_ASM || op == IR_FMT_BEGIN || op == IR_FMT_APPEND_STR ||
                op == IR_FMT_APPEND_INT || op == IR_FMT_FINISH) {
                SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
                if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                      "--direct belum mendukung op %s (gunakan backend default)", ir_op_name(op));
                return false;
            }
        }
    }
    return true;
}

static bool emit_direct_code(
    const IrModule *mod,
    bool is_win,
    DirectBin *code,
    FixList *fixes,
    size_t *fn_offs,
    size_t **label_offs_out
) {
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        label_offs_out[fi] = (size_t *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(size_t));
        if (!label_offs_out[fi]) return false;

        size_t *offs = (size_t *)calloc(fn->slot_count ? fn->slot_count : 1u, sizeof(size_t));
        if (!offs) return false;
        bool has_sret = type_needs_indirect_abi(fn->ret_type);
        size_t local_b = 0;
        size_t sret_off = 0;
        if (has_sret) { local_b = 8u; sret_off = 8u; }
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            uint32_t sz = (fn->slots[s].type && fn->slots[s].type->size > 0) ? fn->slots[s].type->size : 8u;
            uint32_t al = (fn->slots[s].type && fn->slots[s].type->align > 0) ? fn->slots[s].type->align : 8u;
            if (al > 8u) al = 8u;
            local_b = align_up(local_b, al) + sz;
            offs[s] = local_b;
        }
        uint32_t max_args = 0;
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            if ((fn->instrs[i].op == IR_CALL || fn->instrs[i].op == IR_EXTERN_CALL) &&
                fn->instrs[i].arg_count > max_args) {
                max_args = fn->instrs[i].arg_count;
            }
        }
        size_t out_area = is_win ? align_up((size_t)(max_args > 4u ? max_args : 4u) * 8u, 16u)
                                 : align_up((size_t)(max_args > 6u ? (max_args - 6u) : 0u) * 8u, 16u);
        size_t frame_sz = align_up(local_b + out_area, 16u);

        fn_offs[fi] = code->len;
        db_u8(code, 0x55);                               /* push rbp */
        db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xE5); /* mov rbp, rsp */
        db_u8(code, 0x48); db_u8(code, 0x81); db_u8(code, 0xEC); db_u32(code, (uint32_t)frame_sz);

        /* Save incoming integer/pointer params (Win64: rcx,rdx,r8,r9; SysV: rdi,rsi,rdx,rcx,r8,r9) */
        uint32_t pslot_pos = 0;
        uint32_t p_gpr = 0;
        if (has_sret) {
            /* sret is 1st arg (rcx on Win64, rdi on SysV) */
            if (is_win) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0x8D); }
            else        { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xBD); }
            db_u32(code, (uint32_t)(-(int32_t)sret_off));
            p_gpr = 1;
        }
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            if (!fn->slots[s].is_param) continue;
            bool is_ind = type_needs_indirect_abi(fn->slots[s].type);
            bool is_fp = !is_ind && type_is_float(fn->slots[s].type);
            if (is_fp) {
                /* For Win64 positional slot matches arg index; for SysV track separately (rare mixed calls fallback simple). */
                uint32_t fi_p = p_gpr++;
                if (fi_p < 4u) {
                    bool f32 = (fn->slots[s].type->kind == TY_F32);
                    db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x0F); db_u8(code, 0x11);
                    db_u8(code, (uint8_t)(0x85u | (fi_p << 3)));
                    db_u32(code, (uint32_t)(-(int32_t)offs[s]));
                }
                pslot_pos++;
                continue;
            }
            uint32_t gi = p_gpr++;
            if (is_win) {
                if (gi == 0)      { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC8); } /* mov rax, rcx */
                else if (gi == 1) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xD0); } /* mov rax, rdx */
                else if (gi == 2) { db_u8(code, 0x4C); db_u8(code, 0x89); db_u8(code, 0xC0); } /* mov rax, r8 */
                else if (gi == 3) { db_u8(code, 0x4C); db_u8(code, 0x89); db_u8(code, 0xC8); } /* mov rax, r9 */
                else {
                    uint32_t stk_off = 48u + (gi - 4u) * 8u;
                    db_u8(code, 0x48); db_u8(code, 0x8B); db_u8(code, 0x85); db_u32(code, stk_off);
                }
            } else {
                if (gi == 0)      { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xF8); } /* mov rax, rdi */
                else if (gi == 1) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xF0); } /* mov rax, rsi */
                else if (gi == 2) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xD0); } /* mov rax, rdx */
                else if (gi == 3) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC8); } /* mov rax, rcx */
                else if (gi == 4) { db_u8(code, 0x4C); db_u8(code, 0x89); db_u8(code, 0xC0); } /* mov rax, r8 */
                else if (gi == 5) { db_u8(code, 0x4C); db_u8(code, 0x89); db_u8(code, 0xC8); } /* mov rax, r9 */
                else {
                    uint32_t stk_off = 16u + (gi - 6u) * 8u;
                    db_u8(code, 0x48); db_u8(code, 0x8B); db_u8(code, 0x85); db_u32(code, stk_off);
                }
            }
            if (is_ind) {
                db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC1); /* mov rcx, rax */
                em_lea_rax_rbp(code, offs[s]);
                db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC2); /* mov r10, rax */
                em_copy_mem_ptrs_r10_rcx(code, fn->slots[s].type->size);
            } else {
                em_store_rax_rbp(code, fn->slots[s].type, offs[s]);
            }
            pslot_pos++;
        }
        (void)pslot_pos;

        uint32_t epi_label = fn->label_count; /* synthetic epilogue label handled via list */
        size_t *ret_jmps = NULL;
        size_t ret_jmp_cnt = 0, ret_jmp_cap = 0;
        (void)epi_label;

        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            switch (ins->op) {
                case IR_NOP: break;
                case IR_LABEL:
                    if (ins->label_id < fn->label_count) label_offs_out[fi][ins->label_id] = code->len;
                    break;
                case IR_JMP:
                    db_u8(code, 0xE9);
                    fix_push(fixes, FIX_JMP_LABEL, code->len, code->len + 4u, fi, ins->label_id);
                    db_u32(code, 0);
                    break;
                case IR_JMP_IF:
                case IR_JMP_UNLESS:
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    db_u8(code, 0x48); db_u8(code, 0x85); db_u8(code, 0xC0); /* test rax, rax */
                    db_u8(code, 0x0F); db_u8(code, (ins->op == IR_JMP_IF) ? 0x85 : 0x84);
                    fix_push(fixes, FIX_JMP_LABEL, code->len, code->len + 4u, fi, ins->label_id);
                    db_u32(code, 0);
                    break;
                case IR_CONST_INT:
                case IR_CONST_BOOL:
                case IR_CONST_FLOAT:
                    em_mov_rax_imm64(code, ins->imm_u64);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_CONST_NULL:
                    em_mov_rax_imm64(code, 0);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_CONST_STR: {
                    const IrString *s = &mod->strings[ins->str_id];
                    /* lea rax, [rip + disp32] */
                    db_u8(code, 0x48); db_u8(code, 0x8D); db_u8(code, 0x05);
                    fix_push(fixes, FIX_LEA_STR, code->len, code->len + 4u, fi, s->id);
                    db_u32(code, 0);
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    em_mov_rax_imm64(code, (uint64_t)s->data.len);
                    em_store_rax_rbp(code, NULL, offs[ins->dst] - 8u);
                    break;
                }
                case IR_ZERO_MEM: {
                    uint32_t sz = (uint32_t)ins->imm_u64;
                    em_lea_rcx_rbp(code, offs[ins->dst]);
                    db_u8(code, 0x31); db_u8(code, 0xC0); /* xor eax, eax */
                    uint32_t off = 0;
                    while (off + 8u <= sz) {
                        db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0x81); db_u32(code, off);
                        off += 8u;
                    }
                    while (off < sz) {
                        db_u8(code, 0x88); db_u8(code, 0x81); db_u32(code, off);
                        off++;
                    }
                    break;
                }
                case IR_COPY:
                    if (type_is_aggregate(ins->type)) em_copy_mem(code, offs[ins->dst], offs[ins->a], ins->type->size);
                    else {
                        em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                        em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    }
                    break;
                case IR_ADDR_OF:
                    em_lea_rax_rbp(code, offs[ins->a]);
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    break;
                case IR_FIELD_PTR:
                    em_load_rax_rbp(code, NULL, offs[ins->a]);
                    if (ins->imm_u64 > 0) {
                        em_mov_rcx_imm64(code, ins->imm_u64);
                        db_u8(code, 0x48); db_u8(code, 0x01); db_u8(code, 0xC8); /* add rax, rcx */
                    }
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    break;
                case IR_INDEX_PTR:
                    em_load_rax_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                    em_mov_rcx_imm64(code, ins->imm_u64);
                    db_u8(code, 0x48); db_u8(code, 0x0F); db_u8(code, 0xAF); db_u8(code, 0xC1); /* imul rax, rcx */
                    db_u8(code, 0x48); db_u8(code, 0x8B); db_u8(code, 0x8D); db_u32(code, (uint32_t)(-(int32_t)offs[ins->a]));
                    db_u8(code, 0x48); db_u8(code, 0x01); db_u8(code, 0xC8); /* add rax, rcx */
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    break;
                case IR_LOAD:
                    em_load_rcx_rbp(code, NULL, offs[ins->a]);
                    if (type_is_aggregate(ins->type)) {
                        em_lea_rax_rbp(code, offs[ins->dst]);
                        db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC2);
                        em_copy_mem_ptrs_r10_rcx(code, ins->type->size);
                    } else {
                        em_load_rax_from_rcx(code, ins->type);
                        em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    }
                    break;
                case IR_STORE:
                    if (type_is_aggregate(ins->src_type)) {
                        em_load_rax_rbp(code, NULL, offs[ins->a]);
                        db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC2); /* mov r10, dst */
                        em_lea_rcx_rbp(code, offs[ins->b]);
                        em_copy_mem_ptrs_r10_rcx(code, ins->src_type->size);
                    } else {
                        em_load_rax_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                        db_u8(code, 0x48); db_u8(code, 0x8B); db_u8(code, 0x8D); db_u32(code, (uint32_t)(-(int32_t)offs[ins->a]));
                        em_store_rax_to_rcx(code, ins->src_type);
                    }
                    break;
                case IR_STR_PTR:
                    em_load_rax_rbp(code, NULL, offs[ins->a]);
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    break;
                case IR_STR_LEN:
                    em_load_rax_rbp(code, NULL, offs[ins->a] - 8u);
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    break;
                case IR_CAST:
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_NEG:
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    db_u8(code, 0x48); db_u8(code, 0xF7); db_u8(code, 0xD8); /* neg rax */
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_NOT:
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    if (ins->type && ins->type->kind == TY_BOOL) { db_u8(code, 0x83); db_u8(code, 0xF0); db_u8(code, 0x01); }
                    else { db_u8(code, 0x48); db_u8(code, 0xF7); db_u8(code, 0xD0); em_narrow_rax(code, ins->type); }
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR:
                    em_load_rcx_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    if (ins->op == IR_ADD)      { db_u8(code, 0x48); db_u8(code, 0x01); db_u8(code, 0xC8); }
                    else if (ins->op == IR_SUB) { db_u8(code, 0x48); db_u8(code, 0x29); db_u8(code, 0xC8); }
                    else if (ins->op == IR_MUL) { db_u8(code, 0x48); db_u8(code, 0x0F); db_u8(code, 0xAF); db_u8(code, 0xC1); }
                    else if (ins->op == IR_AND) { db_u8(code, 0x48); db_u8(code, 0x21); db_u8(code, 0xC8); }
                    else if (ins->op == IR_OR)  { db_u8(code, 0x48); db_u8(code, 0x09); db_u8(code, 0xC8); }
                    else                        { db_u8(code, 0x48); db_u8(code, 0x31); db_u8(code, 0xC8); }
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_DIV: case IR_MOD: {
                    em_load_rcx_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    if (ins->type && ins->type->is_signed) {
                        db_u8(code, 0x48); db_u8(code, 0x99); /* cqo */
                        db_u8(code, 0x48); db_u8(code, 0xF7); db_u8(code, 0xF9); /* idiv rcx */
                    } else {
                        db_u8(code, 0x31); db_u8(code, 0xD2); /* xor edx, edx */
                        db_u8(code, 0x48); db_u8(code, 0xF7); db_u8(code, 0xF1); /* div rcx */
                    }
                    if (ins->op == IR_MOD) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xD0); } /* mov rax, rdx */
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_SHL: case IR_SHR:
                    em_load_rcx_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    db_u8(code, 0x48); db_u8(code, 0xD3);
                    if (ins->op == IR_SHL)                      db_u8(code, 0xE0);
                    else if (ins->type && ins->type->is_signed) db_u8(code, 0xF8);
                    else                                        db_u8(code, 0xE8);
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_ITOF: {
                    em_load_rax_rbp(code, ins->src_type, offs[ins->a]);
                    bool f32 = (ins->type && ins->type->kind == TY_F32);
                    db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x48); db_u8(code, 0x0F); db_u8(code, 0x2A); db_u8(code, 0xC0); /* cvtsi2ss/sd xmm0, rax */
                    em_store_xmm0_rbp(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_FTOI: {
                    em_load_xmm0_rbp(code, ins->src_type, offs[ins->a]);
                    bool f32 = (ins->src_type && ins->src_type->kind == TY_F32);
                    db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x48); db_u8(code, 0x0F); db_u8(code, 0x2C); db_u8(code, 0xC0); /* cvttss/sd2si rax, xmm0 */
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_FCAST: {
                    em_load_xmm0_rbp(code, ins->src_type, offs[ins->a]);
                    if (ins->src_type->kind == TY_F32 && ins->type->kind == TY_F64) {
                        db_u8(code, 0xF3); db_u8(code, 0x0F); db_u8(code, 0x5A); db_u8(code, 0xC0); /* cvtss2sd */
                    } else if (ins->src_type->kind == TY_F64 && ins->type->kind == TY_F32) {
                        db_u8(code, 0xF2); db_u8(code, 0x0F); db_u8(code, 0x5A); db_u8(code, 0xC0); /* cvtsd2ss */
                    }
                    em_store_xmm0_rbp(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_FNEG: {
                    em_load_rax_rbp(code, ins->type, offs[ins->a]);
                    if (ins->type && ins->type->kind == TY_F32) {
                        em_mov_rcx_imm64(code, 0x80000000ULL);
                    } else {
                        em_mov_rcx_imm64(code, 0x8000000000000000ULL);
                    }
                    db_u8(code, 0x48); db_u8(code, 0x31); db_u8(code, 0xC8); /* xor rax, rcx */
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: {
                    bool f32 = (ins->type && ins->type->kind == TY_F32);
                    em_load_xmm0_rbp(code, ins->type, offs[ins->a]);
                    em_load_xmm1_rbp(code, ins->type, offs[ins->b]);
                    uint8_t opb = (ins->op == IR_FADD) ? 0x58u : (ins->op == IR_FSUB) ? 0x5Cu : (ins->op == IR_FMUL) ? 0x59u : 0x5Eu;
                    db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x0F); db_u8(code, opb); db_u8(code, 0xC1);
                    em_store_xmm0_rbp(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
                case IR_FCMP_LE: case IR_FCMP_GT: case IR_FCMP_GE: {
                    bool f32 = (ins->src_type && ins->src_type->kind == TY_F32);
                    bool flip = (ins->op == IR_FCMP_LT || ins->op == IR_FCMP_LE);
                    em_load_xmm0_rbp(code, ins->src_type, offs[flip ? ins->b : ins->a]);
                    em_load_xmm1_rbp(code, ins->src_type, offs[flip ? ins->a : ins->b]);
                    if (!f32) db_u8(code, 0x66);
                    db_u8(code, 0x0F); db_u8(code, 0x2E); db_u8(code, 0xC1); /* ucomiss/sd xmm0, xmm1 */
                    uint8_t cc = (ins->op == IR_FCMP_EQ) ? 0x94u : (ins->op == IR_FCMP_NE) ? 0x95u :
                                 (ins->op == IR_FCMP_GE || ins->op == IR_FCMP_LE) ? 0x93u : 0x97u;
                    db_u8(code, 0x0F); db_u8(code, cc); db_u8(code, 0xC0);
                    db_u8(code, 0x0F); db_u8(code, 0xB6); db_u8(code, 0xC0);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
                case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                    em_load_rcx_rbp(code, ins->src_type, offs[ins->b]);
                    em_load_rax_rbp(code, ins->src_type, offs[ins->a]);
                    db_u8(code, 0x48); db_u8(code, 0x39); db_u8(code, 0xC8); /* cmp rax, rcx */
                    bool s = ins->src_type && ins->src_type->is_signed;
                    uint8_t cc = 0x94;
                    if (ins->op == IR_CMP_NE)      cc = 0x95;
                    else if (ins->op == IR_CMP_LT) cc = s ? 0x9C : 0x92;
                    else if (ins->op == IR_CMP_LE) cc = s ? 0x9E : 0x96;
                    else if (ins->op == IR_CMP_GT) cc = s ? 0x9F : 0x97;
                    else if (ins->op == IR_CMP_GE) cc = s ? 0x9D : 0x93;
                    db_u8(code, 0x0F); db_u8(code, cc); db_u8(code, 0xC0); /* setCC al */
                    db_u8(code, 0x0F); db_u8(code, 0xB6); db_u8(code, 0xC0); /* movzx eax, al */
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_CALL:
                case IR_EXTERN_CALL: {
                    bool call_sret = type_needs_indirect_abi(ins->type);
                    uint32_t gpr = call_sret ? 1u : 0u;
                    /* Populate all outgoing args first (stack slots + temp pushes), then load regs. */
                    uint32_t reg_max = is_win ? 4u : 6u;
                    for (uint32_t a = 0; a < ins->arg_count; a++) {
                        const IrSlot *arg = &fn->slots[ins->args[a]];
                        if (type_needs_indirect_abi(arg->type)) em_lea_rax_rbp(code, offs[arg->id]);
                        else em_load_rax_rbp(code, arg->type, offs[arg->id]);
                        uint32_t gi = gpr + a;
                        if (gi >= reg_max) {
                            uint32_t stk_slot = is_win ? (gi * 8u) : ((gi - reg_max) * 8u);
                            db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0x84); db_u8(code, 0x24);
                            db_u32(code, stk_slot); /* mov [rsp + stk_slot], rax */
                        } else {
                            /* Save into shadow/temp? Push right-to-left? Even simpler: push in order? No: store into a scratch slot isn't needed if we reload below! */
                        }
                    }
                    /* Load register args from slots (no clobber since each slot sits in [rbp-off]). */
                    if (call_sret && ins->dst >= 0) {
                        em_lea_rax_rbp(code, offs[ins->dst]);
                        if (is_win) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC1); }
                        else        { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC7); }
                    }
                    for (uint32_t a = 0; a < ins->arg_count; a++) {
                        uint32_t gi = gpr + a;
                        if (gi >= reg_max) break;
                        const IrSlot *arg = &fn->slots[ins->args[a]];
                        if (!type_needs_indirect_abi(arg->type) && type_is_float(arg->type)) {
                            if (gi < 4u) {
                                bool f32 = (arg->type->kind == TY_F32);
                                db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x0F); db_u8(code, 0x10);
                                db_u8(code, (uint8_t)(0x85u | (gi << 3)));
                                db_u32(code, (uint32_t)(-(int32_t)offs[arg->id]));
                            }
                            continue;
                        }
                        if (type_needs_indirect_abi(arg->type)) em_lea_rax_rbp(code, offs[arg->id]);
                        else em_load_rax_rbp(code, arg->type, offs[arg->id]);
                        if (is_win) {
                            if (gi == 0)      { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC1); }
                            else if (gi == 1) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC2); }
                            else if (gi == 2) { db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC0); }
                            else if (gi == 3) { db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC1); }
                        } else {
                            if (gi == 0)      { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC7); }
                            else if (gi == 1) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC6); }
                            else if (gi == 2) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC2); }
                            else if (gi == 3) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC1); }
                            else if (gi == 4) { db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC0); }
                            else if (gi == 5) { db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC1); }
                        }
                    }
                    if (ins->op == IR_CALL) {
                        db_u8(code, 0xE8);
                        fix_push(fixes, FIX_CALL_FN, code->len, code->len + 4u, fi, ins->sym_index);
                        db_u32(code, 0);
                    } else if (is_win) {
                        db_u8(code, 0xFF); db_u8(code, 0x15); /* call qword ptr [rip + iat] */
                        fix_push(fixes, FIX_CALL_EXTERN_IAT, code->len, code->len + 4u, fi, ins->sym_index);
                        db_u32(code, 0);
                    } else {
                        db_u8(code, 0xE8);
                        fix_push(fixes, FIX_CALL_SYSCALL, code->len, code->len + 4u, fi, ins->sym_index);
                        db_u32(code, 0);
                    }
                    if (ins->dst >= 0 && !call_sret) {
                        if (type_is_float(ins->type)) {
                            em_store_xmm0_rbp(code, ins->type, offs[ins->dst]);
                        } else {
                            em_narrow_rax(code, ins->type);
                            em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                        }
                    }
                    break;
                }
                case IR_RET:
                    if (ins->a >= 0) {
                        if (has_sret) {
                            db_u8(code, 0x48); db_u8(code, 0x8B); db_u8(code, 0x85); db_u32(code, (uint32_t)(-(int32_t)sret_off));
                            db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC2);
                            em_lea_rcx_rbp(code, offs[ins->a]);
                            em_copy_mem_ptrs_r10_rcx(code, fn->ret_type->size);
                        } else if (type_is_float(fn->ret_type)) {
                            em_load_xmm0_rbp(code, fn->ret_type, offs[ins->a]);
                        } else {
                            em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                        }
                    }
                    db_u8(code, 0xE9);
                    if (ret_jmp_cnt == ret_jmp_cap) {
                        size_t nc = ret_jmp_cap ? ret_jmp_cap * 2u : 8u;
                        size_t *g = (size_t *)realloc(ret_jmps, nc * sizeof(size_t));
                        if (g) { ret_jmps = g; ret_jmp_cap = nc; }
                    }
                    if (ret_jmp_cnt < ret_jmp_cap) ret_jmps[ret_jmp_cnt++] = code->len;
                    db_u32(code, 0);
                    break;
                default: break;
            }
        }

        size_t epi_off = code->len;
        for (size_t k = 0; k < ret_jmp_cnt; k++) {
            patch_i32(code, ret_jmps[k], (int32_t)((int64_t)epi_off - (int64_t)(ret_jmps[k] + 4u)));
        }
        free(ret_jmps);
        db_u8(code, 0x48); db_u8(code, 0x81); db_u8(code, 0xC4); db_u32(code, (uint32_t)frame_sz);
        db_u8(code, 0x5D); /* pop rbp */
        db_u8(code, 0xC3); /* ret */
        free(offs);
    }
    return true;
}

typedef struct DllGroup {
    char name[64];
    uint32_t ext_indices[64];
    uint32_t count;
} DllGroup;

bool direct_emit_pe64(const IrModule *mod, DirectBin *out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    if (!mod || mod->main_func_index < 0) return false;
    if (!validate_direct_ir(mod, diags)) return false;

    DirectBin code; memset(&code, 0, sizeof(code));
    FixList fixes; memset(&fixes, 0, sizeof(fixes));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));

    /* _start at offset 0 of .text (RVA 0x1000) */
    db_u8(&code, 0x48); db_u8(&code, 0x83); db_u8(&code, 0xEC); db_u8(&code, 0x28); /* sub rsp, 40 */
    db_u8(&code, 0xE8);
    fix_push(&fixes, FIX_CALL_FN, code.len, code.len + 4u, 0, (uint32_t)mod->main_func_index);
    db_u32(&code, 0);
    db_u8(&code, 0x89); db_u8(&code, 0xC1); /* mov ecx, eax */
    db_u8(&code, 0xFF); db_u8(&code, 0x15); /* call [ExitProcess] */
    size_t exit_iat_fix = code.len;
    db_u32(&code, 0);
    db_u8(&code, 0x0F); db_u8(&code, 0x0B); /* ud2 */

    bool ok = emit_direct_code(mod, true, &code, &fixes, fn_offs, lbl_offs);
    if (!ok) goto cleanup;

    /* Group externs by DLL name (always ensure kernel32.dll!ExitProcess is imported). */
    DllGroup groups[16];
    uint32_t group_count = 0;
    memset(groups, 0, sizeof(groups));
    uint32_t exit_ext_idx = UINT32_MAX;
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        const IrExtern *ex = &mod->externs[i];
        char dname[64];
        size_t dl = ex->lib_name.len < 63u ? ex->lib_name.len : 63u;
        memcpy(dname, ex->lib_name.data, dl); dname[dl] = '\0';
        if (dl == 0) { memcpy(dname, "kernel32.dll", 13u); }
        if (str_eq_cstr(ex->sym_name, "ExitProcess")) exit_ext_idx = i;
        uint32_t gi = UINT32_MAX;
        for (uint32_t g = 0; g < group_count; g++) {
            if (strcmp(groups[g].name, dname) == 0) { gi = g; break; }
        }
        if (gi == UINT32_MAX && group_count < 16u) {
            gi = group_count++;
            snprintf(groups[gi].name, sizeof(groups[gi].name), "%s", dname);
        }
        if (gi != UINT32_MAX && groups[gi].count < 64u) {
            groups[gi].ext_indices[groups[gi].count++] = i;
        }
    }
    if (exit_ext_idx == UINT32_MAX) {
        uint32_t gi = UINT32_MAX;
        for (uint32_t g = 0; g < group_count; g++) {
            if (strcmp(groups[g].name, "kernel32.dll") == 0) { gi = g; break; }
        }
        if (gi == UINT32_MAX && group_count < 16u) {
            gi = group_count++;
            memcpy(groups[gi].name, "kernel32.dll", 13u);
        }
        if (gi != UINT32_MAX && groups[gi].count < 64u) {
            groups[gi].ext_indices[groups[gi].count++] = UINT32_MAX; /* synthetic ExitProcess */
        }
    }

    size_t text_vsize = code.len;
    size_t text_rsize = align_up(text_vsize, 0x200u);
    size_t text_rva = 0x1000u;
    size_t rdata_rva = text_rva + align_up(text_vsize, 0x1000u);

    /* Build .rdata: strings + IDT + ILT + IAT + Hint/Name + DLL names */
    DirectBin rdata; memset(&rdata, 0, sizeof(rdata));
    size_t *str_rvas = (size_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(size_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        str_rvas[i] = rdata_rva + rdata.len;
        if (mod->strings[i].data.len > 0) db_bytes(&rdata, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&rdata, 0);
    }
    db_pad_to(&rdata, 8u);
    size_t idt_off = rdata.len;
    size_t idt_rva = rdata_rva + idt_off;
    size_t idt_sz = (size_t)(group_count + 1u) * 20u;
    db_zeros(&rdata, idt_sz);

    size_t *ext_iat_rva = (size_t *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(size_t));
    size_t synth_exit_iat_rva = 0;
    size_t iat_start_off = 0, iat_end_off = 0;

    for (uint32_t g = 0; g < group_count; g++) {
        db_pad_to(&rdata, 8u);
        size_t ilt_off = rdata.len;
        size_t ilt_rva = rdata_rva + ilt_off;
        db_zeros(&rdata, (size_t)(groups[g].count + 1u) * 8u);

        size_t iat_off = rdata.len;
        size_t iat_rva = rdata_rva + iat_off;
        if (g == 0) iat_start_off = iat_off;
        db_zeros(&rdata, (size_t)(groups[g].count + 1u) * 8u);
        iat_end_off = rdata.len;

        size_t dll_name_rva = rdata_rva + rdata.len;
        db_bytes(&rdata, groups[g].name, strlen(groups[g].name) + 1u);

        for (uint32_t k = 0; k < groups[g].count; k++) {
            uint32_t ei = groups[g].ext_indices[k];
            const char *sname = (ei == UINT32_MAX) ? "ExitProcess" : NULL;
            size_t slen = (ei == UINT32_MAX) ? strlen(sname) : mod->externs[ei].sym_name.len;
            db_pad_to(&rdata, 2u);
            size_t hn_rva = rdata_rva + rdata.len;
            db_u16(&rdata, 0); /* hint */
            if (ei == UINT32_MAX) db_bytes(&rdata, sname, slen + 1u);
            else { db_bytes(&rdata, mod->externs[ei].sym_name.data, slen); db_u8(&rdata, 0); }
            patch_u64(&rdata, ilt_off + (size_t)k * 8u, hn_rva);
            patch_u64(&rdata, iat_off + (size_t)k * 8u, hn_rva);
            if (ei == UINT32_MAX) synth_exit_iat_rva = iat_rva + (size_t)k * 8u;
            else                  ext_iat_rva[ei] = iat_rva + (size_t)k * 8u;
        }
        size_t desc = idt_off + (size_t)g * 20u;
        patch_u32(&rdata, desc + 0, (uint32_t)ilt_rva);
        patch_u32(&rdata, desc + 12, (uint32_t)dll_name_rva);
        patch_u32(&rdata, desc + 16, (uint32_t)iat_rva);
    }
    if (exit_ext_idx != UINT32_MAX) synth_exit_iat_rva = ext_iat_rva[exit_ext_idx];

    /* Resolve fixups in .text */
    patch_i32(&code, exit_iat_fix, (int32_t)((int64_t)synth_exit_iat_rva - (int64_t)(text_rva + exit_iat_fix + 4u)));
    for (size_t i = 0; i < fixes.count; i++) {
        const Fixup *fx = &fixes.items[i];
        int64_t target_rva = 0;
        if (fx->kind == FIX_JMP_LABEL)      target_rva = (int64_t)(text_rva + lbl_offs[fx->fn_idx][fx->target_id]);
        else if (fx->kind == FIX_CALL_FN)   target_rva = (int64_t)(text_rva + fn_offs[fx->target_id]);
        else if (fx->kind == FIX_CALL_EXTERN_IAT) target_rva = (int64_t)ext_iat_rva[fx->target_id];
        else if (fx->kind == FIX_LEA_STR)   target_rva = (int64_t)str_rvas[fx->target_id];
        else continue;
        patch_i32(&code, fx->patch_off, (int32_t)(target_rva - (int64_t)(text_rva + fx->next_ip)));
    }

    size_t rdata_vsize = rdata.len;
    size_t rdata_rsize = align_up(rdata_vsize, 0x200u);
    size_t size_of_image = rdata_rva + align_up(rdata_vsize, 0x1000u);
    size_t hdr_size = 0x200u;

    /* DOS header */
    db_u8(out, 'M'); db_u8(out, 'Z'); db_zeros(out, 58); db_u32(out, 0x40u);
    /* PE signature + COFF header */
    db_bytes(out, "PE\0\0", 4);
    db_u16(out, 0x8664u);          /* Machine: AMD64 */
    db_u16(out, 2u);               /* NumberOfSections */
    db_u32(out, 0u);               /* TimeDateStamp (deterministic!) */
    db_u32(out, 0u); db_u32(out, 0u);
    db_u16(out, 240u);             /* SizeOfOptionalHeader */
    db_u16(out, 0x0022u);          /* EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE */
    /* OptionalHeader64 */
    db_u16(out, 0x020Bu);          /* PE32+ */
    db_u8(out, 1); db_u8(out, 0);
    db_u32(out, (uint32_t)text_rsize);
    db_u32(out, (uint32_t)rdata_rsize);
    db_u32(out, 0u);
    db_u32(out, (uint32_t)text_rva);      /* AddressOfEntryPoint */
    db_u32(out, (uint32_t)text_rva);      /* BaseOfCode */
    db_u64(out, 0x140000000ULL);          /* ImageBase */
    db_u32(out, 0x1000u);                 /* SectionAlignment */
    db_u32(out, 0x200u);                  /* FileAlignment */
    db_u16(out, 6); db_u16(out, 0);       /* OS version */
    db_u16(out, 0); db_u16(out, 0);
    db_u16(out, 6); db_u16(out, 0);       /* Subsystem version */
    db_u32(out, 0);
    db_u32(out, (uint32_t)size_of_image);
    db_u32(out, (uint32_t)hdr_size);
    db_u32(out, 0);
    db_u16(out, 3u);                      /* WINDOWS_CUI */
    db_u16(out, 0x0160u);                 /* HIGH_ENTROPY_VA | DYNAMIC_BASE | NX_COMPAT */
    db_u64(out, 0x100000ULL); db_u64(out, 0x1000ULL);
    db_u64(out, 0x100000ULL); db_u64(out, 0x1000ULL);
    db_u32(out, 0); db_u32(out, 16u);
    /* DataDirectories (16 * 8 = 128 bytes) */
    for (int d = 0; d < 16; d++) {
        if (d == 1)      { db_u32(out, (uint32_t)idt_rva); db_u32(out, (uint32_t)idt_sz); }
        else if (d == 12){ db_u32(out, (uint32_t)(rdata_rva + iat_start_off)); db_u32(out, (uint32_t)(iat_end_off - iat_start_off)); }
        else             { db_u32(out, 0); db_u32(out, 0); }
    }
    /* Section 1: .text */
    db_bytes(out, ".text\0\0\0", 8);
    db_u32(out, (uint32_t)text_vsize); db_u32(out, (uint32_t)text_rva);
    db_u32(out, (uint32_t)text_rsize); db_u32(out, (uint32_t)hdr_size);
    db_zeros(out, 12); db_u32(out, 0x60000020u); /* CODE | EXECUTE | READ */
    /* Section 2: .rdata (RW so loader writes IAT cleanly) */
    db_bytes(out, ".rdata\0\0", 8);
    db_u32(out, (uint32_t)rdata_vsize); db_u32(out, (uint32_t)rdata_rva);
    db_u32(out, (uint32_t)rdata_rsize); db_u32(out, (uint32_t)(hdr_size + text_rsize));
    db_zeros(out, 12); db_u32(out, 0xC0000040u); /* INITIALIZED_DATA | READ | WRITE */
    db_pad_to(out, 0x200u);
    db_bytes(out, code.data, code.len);
    db_pad_to(out, 0x200u);
    db_bytes(out, rdata.data, rdata.len);
    db_pad_to(out, 0x200u);

    free(str_rvas);
    free(ext_iat_rva);
    direct_bin_destroy(&rdata);
cleanup:
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fixes.items);
    direct_bin_destroy(&code);
    return ok;
}

bool direct_emit_elf64_x64(const IrModule *mod, DirectBin *out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    if (!mod || mod->main_func_index < 0) return false;
    if (!validate_direct_ir(mod, diags)) return false;

    DirectBin code; memset(&code, 0, sizeof(code));
    FixList fixes; memset(&fixes, 0, sizeof(fixes));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));

    /* _start at VA 0x401000 */
    db_u8(&code, 0x31); db_u8(&code, 0xED);                         /* xor ebp, ebp */
    db_u8(&code, 0x48); db_u8(&code, 0x83); db_u8(&code, 0xE4); db_u8(&code, 0xF0); /* and rsp, -16 */
    db_u8(&code, 0xE8);
    fix_push(&fixes, FIX_CALL_FN, code.len, code.len + 4u, 0, (uint32_t)mod->main_func_index);
    db_u32(&code, 0);
    db_u8(&code, 0x89); db_u8(&code, 0xC7);                         /* mov edi, eax */
    db_u8(&code, 0xB8); db_u32(&code, 60u);                         /* mov eax, 60 */
    db_u8(&code, 0x0F); db_u8(&code, 0x05);                         /* syscall */
    db_u8(&code, 0x0F); db_u8(&code, 0x0B);                         /* ud2 */

    /* Inline Linux syscall stubs */
    size_t stub_read = code.len;
    db_u8(&code, 0x31); db_u8(&code, 0xC0); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_write = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 1u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_open = code.len;
    /* mov r10, rdx; mov rdx, rsi; mov rsi, rdi; mov rdi, -100; mov eax, 257; syscall; ret */
    db_bytes(&code, "\x49\x89\xD2\x48\x89\xF2\x48\x89\xFE\x48\xC7\xC7\x9C\xFF\xFF\xFF\xB8\x01\x01\x00\x00\x0F\x05\xC3", 24);
    size_t stub_close = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 3u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_mmap = code.len;
    db_bytes(&code, "\x49\x89\xCA\xB8\x09\x00\x00\x00\x0F\x05\xC3", 11);
    size_t stub_munmap = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 11u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_exit = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 60u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0x0F); db_u8(&code, 0x0B);

    bool ok = emit_direct_code(mod, false, &code, &fixes, fn_offs, lbl_offs);
    if (!ok) goto cleanup;

    uint64_t text_va = 0x401000ULL;
    size_t text_file_off = 0x1000u;
    size_t ro_file_off = text_file_off + align_up(code.len, 0x1000u);
    uint64_t ro_va = text_va + align_up(code.len, 0x1000u);

    DirectBin ro; memset(&ro, 0, sizeof(ro));
    uint64_t *str_vas = (uint64_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        str_vas[i] = ro_va + ro.len;
        if (mod->strings[i].data.len > 0) db_bytes(&ro, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&ro, 0);
    }

    for (size_t i = 0; i < fixes.count; i++) {
        const Fixup *fx = &fixes.items[i];
        int64_t target_va = 0;
        if (fx->kind == FIX_JMP_LABEL)    target_va = (int64_t)(text_va + lbl_offs[fx->fn_idx][fx->target_id]);
        else if (fx->kind == FIX_CALL_FN) target_va = (int64_t)(text_va + fn_offs[fx->target_id]);
        else if (fx->kind == FIX_LEA_STR) target_va = (int64_t)str_vas[fx->target_id];
        else if (fx->kind == FIX_CALL_SYSCALL) {
            StrView sn = mod->externs[fx->target_id].sym_name;
            if (str_eq_cstr(sn, "cz_linux_read"))        target_va = (int64_t)(text_va + stub_read);
            else if (str_eq_cstr(sn, "cz_linux_write"))  target_va = (int64_t)(text_va + stub_write);
            else if (str_eq_cstr(sn, "cz_linux_open"))   target_va = (int64_t)(text_va + stub_open);
            else if (str_eq_cstr(sn, "cz_linux_close"))  target_va = (int64_t)(text_va + stub_close);
            else if (str_eq_cstr(sn, "cz_linux_mmap"))   target_va = (int64_t)(text_va + stub_mmap);
            else if (str_eq_cstr(sn, "cz_linux_munmap")) target_va = (int64_t)(text_va + stub_munmap);
            else if (str_eq_cstr(sn, "cz_linux_exit"))   target_va = (int64_t)(text_va + stub_exit);
            else {
                SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
                if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                      "--direct linux-x64 tidak mengenal extern '%.*s'", (int)sn.len, sn.data);
                ok = false;
                break;
            }
        }
        patch_i32(&code, fx->patch_off, (int32_t)(target_va - (int64_t)(text_va + fx->next_ip)));
    }

    if (ok) {
        /* Elf64_Ehdr (64 B) */
        db_bytes(out, "\x7F" "ELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00", 16);
        db_u16(out, 2u);            /* ET_EXEC */
        db_u16(out, 62u);           /* EM_X86_64 */
        db_u32(out, 1u);            /* EV_CURRENT */
        db_u64(out, text_va);       /* e_entry */
        db_u64(out, 64u);           /* e_phoff */
        db_u64(out, 0u);            /* e_shoff */
        db_u32(out, 0u);
        db_u16(out, 64u);           /* e_ehsize */
        db_u16(out, 56u);           /* e_phentsize */
        db_u16(out, 2u);            /* e_phnum (RX text + R rodata) */
        db_u16(out, 0u); db_u16(out, 0u); db_u16(out, 0u);
        /* PT_LOAD 1: .text (PF_R | PF_X = 5) */
        db_u32(out, 1u); db_u32(out, 5u);
        db_u64(out, text_file_off); db_u64(out, text_va); db_u64(out, text_va);
        db_u64(out, code.len); db_u64(out, code.len); db_u64(out, 0x1000u);
        /* PT_LOAD 2: .rodata (PF_R = 4) */
        db_u32(out, 1u); db_u32(out, 4u);
        db_u64(out, ro_file_off); db_u64(out, ro_va); db_u64(out, ro_va);
        db_u64(out, ro.len ? ro.len : 1u); db_u64(out, ro.len ? ro.len : 1u); db_u64(out, 0x1000u);

        db_pad_to(out, text_file_off);
        db_bytes(out, code.data, code.len);
        db_pad_to(out, ro_file_off);
        if (ro.len > 0) db_bytes(out, ro.data, ro.len);
        else            db_u8(out, 0);
    }

    free(str_vas);
    direct_bin_destroy(&ro);
cleanup:
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fixes.items);
    direct_bin_destroy(&code);
    return ok;
}
