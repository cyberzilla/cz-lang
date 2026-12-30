#include "direct_internal.h"
#include "../common/ui_theme.h"


static const uint8_t X64_RA_ENC[8] = { 3u, 12u, 13u, 14u, 15u, 8u, 9u, 11u }; /* rbx,r12-r15 + r8,r9,r11 */

static struct {
    bool active;
    size_t map_off[512];
    int8_t map_reg[512];
    uint32_t count;
} g_dra;

static struct {
    bool active;
    size_t map_off[256];
    int8_t map_reg[256];
    uint32_t count;
} g_xra;

static void dxra_clear(void) { g_xra.active = false; g_xra.count = 0; }

static void dxra_bind(const IrFunc *fn, const RegAllocResult *xra, const size_t *offs) {
    g_xra.active = false;
    g_xra.count = 0;
    if (!xra || !xra->slot_reg || !offs) return;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_ASM) return;
    }
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        if (xra->slot_reg[s] >= 0) {
            if (g_xra.count >= 256u) { g_xra.count = 0; return; }
            g_xra.map_off[g_xra.count] = offs[s];
            g_xra.map_reg[g_xra.count] = xra->slot_reg[s];
            g_xra.count++;
        }
    }
    g_xra.active = (g_xra.count > 0);
}

static int8_t dxra_find(size_t neg_off) {
    if (!g_xra.active) return -1;
    for (uint32_t i = 0; i < g_xra.count; i++) {
        if (g_xra.map_off[i] == neg_off) return g_xra.map_reg[i];
    }
    return -1;
}

void dra_clear(void) { g_dra.active = false; g_dra.count = 0; }

void dra_bind(const IrFunc *fn, const RegAllocResult *ra, const size_t *offs) {
    g_dra.active = false;
    g_dra.count = 0;
    if (!ra || !ra->slot_reg || !offs) return;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_ASM) return; /* inline asm may clobber callee-saved regs */
    }
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        if (ra->slot_reg[s] >= 0) {
            if (g_dra.count >= 512u) { g_dra.count = 0; return; }
            g_dra.map_off[g_dra.count] = offs[s];
            g_dra.map_reg[g_dra.count] = ra->slot_reg[s];
            g_dra.count++;
        }
    }
    g_dra.active = (g_dra.count > 0);
}

int8_t dra_find(size_t neg_off) {
    if (!g_dra.active) return -1;
    for (uint32_t i = 0; i < g_dra.count; i++) {
        if (g_dra.map_off[i] == neg_off) return g_dra.map_reg[i];
    }
    return -1;
}

/*
 * Direct Machine-Code Executable Emitter (zero external assembler/linker).
 *   - direct_emit_pe64:      Windows PE64 console .exe with Import Table (IAT/ILT)
 *   - direct_emit_elf64_x64: Linux static ELF64 with inline syscall shims
 */

bool db_reserve(DirectBin *b, size_t extra) {
    if (b->oom) return false;
    if (b->len + extra <= b->cap) return true;
    if (extra > SIZE_MAX - b->len) { b->oom = true; return false; }
    size_t nc = b->cap ? b->cap * 2u : 4096u;
    while (nc < b->len + extra) {
        if (nc > SIZE_MAX / 2u) { nc = b->len + extra; break; }
        nc *= 2u;
    }
    uint8_t *g = (uint8_t *)realloc(b->data, nc);
    if (!g) { b->oom = true; return false; }
    b->data = g;
    b->cap = nc;
    return true;
}

void db_u8(DirectBin *b, uint8_t v)   { if (db_reserve(b, 1)) b->data[b->len++] = v; }
void db_u16(DirectBin *b, uint16_t v) { db_u8(b, (uint8_t)v); db_u8(b, (uint8_t)(v >> 8)); }
void db_u32(DirectBin *b, uint32_t v) {
    db_u8(b, (uint8_t)v); db_u8(b, (uint8_t)(v >> 8));
    db_u8(b, (uint8_t)(v >> 16)); db_u8(b, (uint8_t)(v >> 24));
}
void db_u64(DirectBin *b, uint64_t v) {
    db_u32(b, (uint32_t)v); db_u32(b, (uint32_t)(v >> 32));
}
void db_bytes(DirectBin *b, const void *src, size_t n) {
    if (n == 0 || !db_reserve(b, n)) return;
    memcpy(b->data + b->len, src, n);
    b->len += n;
}
void db_zeros(DirectBin *b, size_t n) {
    if (n == 0 || !db_reserve(b, n)) return;
    memset(b->data + b->len, 0, n);
    b->len += n;
}
void db_pad_to(DirectBin *b, size_t align) {
    size_t rem = b->len % align;
    if (rem) db_zeros(b, align - rem);
}
void patch_u32(DirectBin *b, size_t off, uint32_t v) {
    if (off + 4u > b->len) return;
    b->data[off + 0] = (uint8_t)v;
    b->data[off + 1] = (uint8_t)(v >> 8);
    b->data[off + 2] = (uint8_t)(v >> 16);
    b->data[off + 3] = (uint8_t)(v >> 24);
}
void patch_i32(DirectBin *b, size_t off, int32_t v) { patch_u32(b, off, (uint32_t)v); }
void patch_u64(DirectBin *b, size_t off, uint64_t v) {
    patch_u32(b, off, (uint32_t)v);
    patch_u32(b, off + 4u, (uint32_t)(v >> 32));
}
size_t db_jmp_rel32(DirectBin *c) {
    db_u8(c, 0xE9);
    size_t off = c->len;
    db_u32(c, 0);
    return off;
}
size_t db_jcc_rel32(DirectBin *c, uint8_t cc) {
    db_u8(c, 0x0F); db_u8(c, cc);
    size_t off = c->len;
    db_u32(c, 0);
    return off;
}
void db_patch_here(DirectBin *c, size_t fix_off) {
    patch_i32(c, fix_off, (int32_t)((int64_t)c->len - (int64_t)(fix_off + 4u)));
}
void db_jmp_to(DirectBin *c, size_t target_off) {
    db_u8(c, 0xE9);
    db_u32(c, (uint32_t)(int32_t)((int64_t)target_off - (int64_t)(c->len + 4u)));
}
void db_call_to(DirectBin *c, size_t target_off) {
    db_u8(c, 0xE8);
    db_u32(c, (uint32_t)(int32_t)((int64_t)target_off - (int64_t)(c->len + 4u)));
}


void direct_bin_destroy(DirectBin *bin) {
    if (!bin) return;
    free(bin->data);
    memset(bin, 0, sizeof(*bin));
}

size_t align_up(size_t v, size_t a) {
    return a <= 1u ? v : ((v + a - 1u) & ~(a - 1u));
}


void fix_push(FixList *fl, FixKind k, size_t patch_off, size_t next_ip, uint32_t fn_idx, uint32_t tid) {
    if (fl->oom) return;
    if (fl->count == fl->cap) {
        size_t nc = fl->cap ? fl->cap * 2u : 64u;
        Fixup *g = (Fixup *)realloc(fl->items, nc * sizeof(Fixup));
        if (!g) { fl->oom = true; return; }
        fl->items = g; fl->cap = nc;
    }
    fl->items[fl->count++] = (Fixup){ k, patch_off, next_ip, fn_idx, tid };
}
void db_call_iat_fix(DirectBin *c, FixList *fixes, uint32_t iat_id) {
    db_u8(c, 0xFF); db_u8(c, 0x15);
    fix_push(fixes, FIX_CALL_SYS_IAT, c->len, c->len + 4u, 0, iat_id);
    db_u32(c, 0);
}

const uint8_t X11_KEYMAP_NORM[54] = {
    0, 0, '1','2','3','4','5','6','7','8','9','0','-','=', 0, 0,
    'q','w','e','r','t','y','u','i','o','p','[',']', 0, 0,
    'a','s','d','f','g','h','j','k','l',';','\'','`', 0, '\\',
    'z','x','c','v','b','n','m',',','.','/'
};
const uint8_t X11_KEYMAP_SHIFT[54] = {
    0, 0, '!','@','#','$','%','^','&','*','(',')','_','+', 0, 0,
    'Q','W','E','R','T','Y','U','I','O','P','{','}', 0, 0,
    'A','S','D','F','G','H','J','K','L',':','"','~', 0, '|',
    'Z','X','C','V','B','N','M','<','>','?'
};


/* x86-64 micro-emitters (all operate on rbp-relative stack slots) */
static void em_mov_rax_imm64(DirectBin *c, uint64_t v) {
    if (v == 0) { db_u8(c, 0x31); db_u8(c, 0xC0); } /* xor eax, eax */
    else if (v <= 0xFFFFFFFFULL) { db_u8(c, 0xB8); db_u32(c, (uint32_t)v); } /* mov eax, imm32 (zero-extends) */
    else { db_u8(c, 0x48); db_u8(c, 0xB8); db_u64(c, v); }
}

static bool imm_is_canon(uint64_t v, const Type *t) {
    if (!t || type_is_float(t) || type_is_aggregate(t)) return false;
    switch (t->kind) {
        case TY_BOOL: return v == 0u || v == 1u;
        case TY_U8:   return v <= 0xFFu;
        case TY_I8:   return v == (uint64_t)(int64_t)(int8_t)(v & 0xFFu);
        case TY_U16:  return v <= 0xFFFFu;
        case TY_I16:  return v == (uint64_t)(int64_t)(int16_t)(v & 0xFFFFu);
        case TY_U32:  return v <= 0xFFFFFFFFu;
        case TY_I32:  return v == (uint64_t)(int64_t)(int32_t)(v & 0xFFFFFFFFu);
        default:      return true;
    }
}

static bool imm_is_pow2_shift(uint64_t v, uint32_t *out_sh) {
    if (v == 0u || (v & (v - 1u)) != 0u) return false;
    uint32_t sh = 0u;
    while ((v >> sh) != 1u) sh++;
    *out_sh = sh;
    return true;
}

static bool can_fold_b_imm(const IrInstr *in, const bool *cok, const uint64_t *cv, uint32_t sc) {
    if (!cok || !cv || in->b < 0 || (uint32_t)in->b >= sc || !cok[in->b]) return false;
    uint64_t v = cv[in->b];
    switch (in->op) {
        case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR:
        case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT: case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE:
            return (uint64_t)(int64_t)(int32_t)v == v;
        case IR_SHL: case IR_SHR:
            return v < 64u;
        case IR_DIV: case IR_MOD: {
            bool is_s = (in->type && in->type->is_signed) || (in->src_type && in->src_type->is_signed);
            uint32_t sh = 0u;
            return !is_s && imm_is_pow2_shift(v, &sh) && (in->op == IR_DIV || v <= 0x80000000ULL);
        }
        default:
            return false;
    }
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
    int8_t rr = dra_find(neg_off);
    if (rr >= 0 && rr < 8) {
        uint8_t pr = X64_RA_ENC[rr];
        db_u8(c, (uint8_t)(0x48u | ((pr >> 3) ? 4u : 0u)));
        db_u8(c, 0x89u);
        db_u8(c, (uint8_t)(0xC0u | ((pr & 7u) << 3)));
        return;
    }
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
static void em_load_rcx_keep_rax(DirectBin *c, size_t neg_off) {
    int8_t rr = dra_find(neg_off);
    if (rr >= 0 && rr < 8) {
        uint8_t pr = X64_RA_ENC[rr];
        db_u8(c, (uint8_t)(0x48u | ((pr >> 3) ? 4u : 0u)));
        db_u8(c, 0x89u);
        db_u8(c, (uint8_t)(0xC1u | ((pr & 7u) << 3)));
        return;
    }
    db_u8(c, 0x48); db_u8(c, 0x8B); db_u8(c, 0x8D);
    db_u32(c, (uint32_t)(-(int32_t)neg_off));
}
static void em_load_rcx_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    int8_t rr = dra_find(neg_off);
    if (rr >= 0 && rr < 8) {
        uint8_t pr = X64_RA_ENC[rr];
        db_u8(c, (uint8_t)(0x48u | ((pr >> 3) ? 4u : 0u)));
        db_u8(c, 0x89u);
        db_u8(c, (uint8_t)(0xC1u | ((pr & 7u) << 3))); /* mov rcx, reg */
        return;
    }
    /* load into rax then mov rcx, rax (compact & zero edge-case bugs) */
    em_load_rax_rbp(c, t, neg_off);
    db_u8(c, 0x48); db_u8(c, 0x89); db_u8(c, 0xC1); /* mov rcx, rax */
}
static void em_store_rax_rbp_raw(DirectBin *c, const Type *t, size_t neg_off) {
    int8_t rr = dra_find(neg_off);
    if (rr >= 0 && rr < 8) {
        uint8_t pr = X64_RA_ENC[rr];
        db_u8(c, (uint8_t)(0x48u | ((pr >> 3) ? 1u : 0u)));
        db_u8(c, 0x89u);
        db_u8(c, (uint8_t)(0xC0u | (pr & 7u)));
        return;
    }
    uint32_t sz = (t && t->size > 0) ? t->size : 8u;
    int32_t d = -(int32_t)neg_off;
    if (sz == 1u)      { db_u8(c, 0x88); db_u8(c, 0x85); }
    else if (sz == 2u) { db_u8(c, 0x66); db_u8(c, 0x89); db_u8(c, 0x85); }
    else if (sz == 4u) { db_u8(c, 0x89); db_u8(c, 0x85); }
    else               { db_u8(c, 0x48); db_u8(c, 0x89); db_u8(c, 0x85); }
    db_u32(c, (uint32_t)d);
}
static void em_store_rax_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    if (dra_find(neg_off) >= 0) {
        uint32_t sz = (t && t->size > 0) ? t->size : 8u;
        bool s = t && !type_is_float(t) && t->is_signed;
        if (sz == 1u) { db_u8(c, 0x48); db_u8(c, 0x0F); db_u8(c, s ? 0xBE : 0xB6); db_u8(c, 0xC0); }
        else if (sz == 2u) { db_u8(c, 0x48); db_u8(c, 0x0F); db_u8(c, s ? 0xBF : 0xB7); db_u8(c, 0xC0); }
        else if (sz == 4u) {
            if (s) { db_u8(c, 0x48); db_u8(c, 0x63); db_u8(c, 0xC0); }
            else   { db_u8(c, 0x89); db_u8(c, 0xC0); }
        }
    }
    em_store_rax_rbp_raw(c, t, neg_off);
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
    if (sz > 64u) {
        db_u8(c, 0x56); /* push rsi */
        db_u8(c, 0x57); /* push rdi */
        db_bytes(c, "\x4C\x89\xD7", 3); /* mov rdi, r10 */
        db_bytes(c, "\x48\x89\xCE", 3); /* mov rsi, rcx */
        db_u8(c, 0xFC); /* cld */
        uint32_t qw = sz / 8u;
        if (qw > 0u) {
            db_u8(c, 0xB9); db_u32(c, qw); /* mov ecx, qw */
            db_bytes(c, "\xF3\x48\xA5", 3); /* rep movsq */
        }
        uint32_t rem = sz & 7u;
        for (uint32_t r = 0; r < rem; r++) db_u8(c, 0xA4); /* movsb */
        db_u8(c, 0x5F); /* pop rdi */
        db_u8(c, 0x5E); /* pop rsi */
        return;
    }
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
    if (sz > 64u) {
        db_u8(c, 0x56); /* push rsi */
        db_u8(c, 0x57); /* push rdi */
        db_bytes(c, "\x4C\x89\xD7", 3); /* mov rdi, r10 */
        db_bytes(c, "\x48\x89\xCE", 3); /* mov rsi, rcx */
        db_u8(c, 0xFC); /* cld */
        uint32_t qw = sz / 8u;
        if (qw > 0u) {
            db_u8(c, 0xB9); db_u32(c, qw); /* mov ecx, qw */
            db_bytes(c, "\xF3\x48\xA5", 3); /* rep movsq */
        }
        uint32_t rem = sz & 7u;
        for (uint32_t r = 0; r < rem; r++) db_u8(c, 0xA4); /* movsb */
        db_u8(c, 0x5F); /* pop rdi */
        db_u8(c, 0x5E); /* pop rsi */
        return;
    }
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
    int8_t xr = dxra_find(neg_off);
    if (xr >= 0 && xr < 8) {
        db_u8(c, 0x41); db_u8(c, 0x0F); db_u8(c, 0x28); db_u8(c, (uint8_t)(0xC0u | (uint8_t)xr)); /* movaps xmm0, xmm(8+xr) */
        return;
    }
    bool f32 = (t && t->kind == TY_F32);
    db_u8(c, f32 ? 0xF3 : 0xF2); db_u8(c, 0x0F); db_u8(c, 0x10); db_u8(c, 0x85);
    db_u32(c, (uint32_t)(-(int32_t)neg_off));
}
static void em_load_xmm1_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    int8_t xr = dxra_find(neg_off);
    if (xr >= 0 && xr < 8) {
        db_u8(c, 0x41); db_u8(c, 0x0F); db_u8(c, 0x28); db_u8(c, (uint8_t)(0xC8u | (uint8_t)xr)); /* movaps xmm1, xmm(8+xr) */
        return;
    }
    bool f32 = (t && t->kind == TY_F32);
    db_u8(c, f32 ? 0xF3 : 0xF2); db_u8(c, 0x0F); db_u8(c, 0x10); db_u8(c, 0x8D);
    db_u32(c, (uint32_t)(-(int32_t)neg_off));
}
static void em_store_xmm0_rbp(DirectBin *c, const Type *t, size_t neg_off) {
    int8_t xr = dxra_find(neg_off);
    if (xr >= 0 && xr < 8) {
        db_u8(c, 0x44); db_u8(c, 0x0F); db_u8(c, 0x28); db_u8(c, (uint8_t)(0xC0u | ((uint8_t)xr << 3))); /* movaps xmm(8+xr), xmm0 */
        return;
    }
    bool f32 = (t && t->kind == TY_F32);
    db_u8(c, f32 ? 0xF3 : 0xF2); db_u8(c, 0x0F); db_u8(c, 0x11); db_u8(c, 0x85);
    db_u32(c, (uint32_t)(-(int32_t)neg_off));
}

static bool parse_asm_imm(const char *s, uint64_t *out) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '\0') return false;
    char *end = NULL;
    size_t sl = strlen(s);
    if (sl > 1u && (s[sl - 1u] == 'h' || s[sl - 1u] == 'H')) {
        *out = strtoull(s, &end, 16);
        return end == s + sl - 1u;
    }
    if (s[0] == '-') {
        int64_t sv = strtoll(s, &end, 0);
        while (*end == ' ' || *end == '\t') end++;
        if (*end != '\0') return false;
        *out = (uint64_t)sv;
        return true;
    }
    *out = strtoull(s, &end, 0);
    while (*end == ' ' || *end == '\t') end++;
    return *end == '\0';
}

static int parse_gpr(const char *tok, bool *out_is64) {
    static const char *const R64[16] = {
        "rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
        "r8","r9","r10","r11","r12","r13","r14","r15"
    };
    static const char *const R32[16] = {
        "eax","ecx","edx","ebx","esp","ebp","esi","edi",
        "r8d","r9d","r10d","r11d","r12d","r13d","r14d","r15d"
    };
    for (int i = 0; i < 16; i++) {
        if (strcmp(tok, R64[i]) == 0) { *out_is64 = true; return i; }
        if (strcmp(tok, R32[i]) == 0) { *out_is64 = false; return i; }
    }
    return -1;
}

static void asm_emit_rex(DirectBin *c, bool w, int reg, int rm) {
    uint8_t rex = 0x40u | (w ? 8u : 0u) | ((reg & 8) ? 4u : 0u) | ((rm & 8) ? 1u : 0u);
    if (rex != 0x40u) db_u8(c, rex);
}

static bool emit_asm_line(DirectBin *code, const char *raw, size_t len, DiagList *diags) {
    char buf[256];
    size_t n = 0;
    for (size_t i = 0; i < len && n + 1u < sizeof(buf); i++) {
        char ch = raw[i];
        if (ch == ';') break;
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        if (ch == '\t' || ch == '\r' || ch == '\n') ch = ' ';
        if (ch == ' ' && (n == 0 || buf[n - 1u] == ' ')) continue;
        buf[n++] = ch;
    }
    while (n > 0 && buf[n - 1u] == ' ') n--;
    buf[n] = '\0';
    if (n == 0) return true;

    /* Zero-operand x86-64 instructions */
    if (strcmp(buf, "nop") == 0)    { db_u8(code, 0x90); return true; }
    if (strcmp(buf, "ret") == 0)    { db_u8(code, 0xC3); return true; }
    if (strcmp(buf, "syscall") == 0){ db_u8(code, 0x0F); db_u8(code, 0x05); return true; }
    if (strcmp(buf, "cpuid") == 0)  { db_u8(code, 0x0F); db_u8(code, 0xA2); return true; }
    if (strcmp(buf, "rdtsc") == 0)  { db_u8(code, 0x0F); db_u8(code, 0x31); return true; }
    if (strcmp(buf, "pause") == 0)  { db_u8(code, 0xF3); db_u8(code, 0x90); return true; }
    if (strcmp(buf, "cli") == 0)    { db_u8(code, 0xFA); return true; }
    if (strcmp(buf, "sti") == 0)    { db_u8(code, 0xFB); return true; }
    if (strcmp(buf, "hlt") == 0)    { db_u8(code, 0xF4); return true; }
    if (strcmp(buf, "lfence") == 0) { db_bytes(code, "\x0F\xAE\xE8", 3); return true; }
    if (strcmp(buf, "sfence") == 0) { db_bytes(code, "\x0F\xAE\xF8", 3); return true; }
    if (strcmp(buf, "mfence") == 0) { db_bytes(code, "\x0F\xAE\xF0", 3); return true; }
    if (strcmp(buf, "int3") == 0 || strcmp(buf, "int 3") == 0) { db_u8(code, 0xCC); return true; }
    if (strcmp(buf, "ud2") == 0)    { db_u8(code, 0x0F); db_u8(code, 0x0B); return true; }
    if (strcmp(buf, "clc") == 0)    { db_u8(code, 0xF8); return true; }
    if (strcmp(buf, "stc") == 0)    { db_u8(code, 0xF9); return true; }
    if (strcmp(buf, "cld") == 0)    { db_u8(code, 0xFC); return true; }
    if (strcmp(buf, "std") == 0)    { db_u8(code, 0xFD); return true; }
    if (strcmp(buf, "cqo") == 0)    { db_u8(code, 0x48); db_u8(code, 0x99); return true; }
    if (strcmp(buf, "cdq") == 0)    { db_u8(code, 0x99); return true; }

    if (strncmp(buf, "db ", 3) == 0) {
        const char *p = buf + 3;
        while (*p) {
            while (*p == ' ' || *p == ',') p++;
            if (!*p) break;
            char tok[32]; size_t tl = 0;
            while (*p && *p != ',' && *p != ' ' && tl + 1u < sizeof(tok)) tok[tl++] = *p++;
            tok[tl] = '\0';
            uint64_t bv = 0;
            if (!parse_asm_imm(tok, &bv) || bv > 255u) goto unsupported;
            db_u8(code, (uint8_t)bv);
        }
        return true;
    }

    /* Split mnemonic + op1 [, op2] */
    char mnem[32], op1[64], op2[64];
    mnem[0] = op1[0] = op2[0] = '\0';
    const char *p = buf;
    size_t ml = 0;
    while (*p && *p != ' ' && ml + 1u < sizeof(mnem)) mnem[ml++] = *p++;
    mnem[ml] = '\0';
    while (*p == ' ') p++;
    const char *comma = strchr(p, ',');
    if (!comma) {
        size_t l1 = strlen(p);
        if (l1 >= sizeof(op1)) l1 = sizeof(op1) - 1u;
        memcpy(op1, p, l1); op1[l1] = '\0';
        while (l1 > 0 && op1[l1 - 1u] == ' ') op1[--l1] = '\0';
    } else {
        size_t l1 = (size_t)(comma - p);
        if (l1 >= sizeof(op1)) l1 = sizeof(op1) - 1u;
        memcpy(op1, p, l1); op1[l1] = '\0';
        while (l1 > 0 && op1[l1 - 1u] == ' ') op1[--l1] = '\0';
        const char *q = comma + 1;
        while (*q == ' ') q++;
        size_t l2 = strlen(q);
        if (l2 >= sizeof(op2)) l2 = sizeof(op2) - 1u;
        memcpy(op2, q, l2); op2[l2] = '\0';
        while (l2 > 0 && op2[l2 - 1u] == ' ') op2[--l2] = '\0';
    }

    bool w1 = false, w2 = false;
    int r1 = op1[0] ? parse_gpr(op1, &w1) : -1;
    int r2 = op2[0] ? parse_gpr(op2, &w2) : -1;
    uint64_t imm = 0;
    bool has_imm2 = op2[0] && r2 < 0 && parse_asm_imm(op2, &imm);

    /* Single-operand GPR instructions */
    if (r1 >= 0 && op2[0] == '\0') {
        if (strcmp(mnem, "push") == 0 && w1) {
            if (r1 & 8) db_u8(code, 0x41);
            db_u8(code, (uint8_t)(0x50 + (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "pop") == 0 && w1) {
            if (r1 & 8) db_u8(code, 0x41);
            db_u8(code, (uint8_t)(0x58 + (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "not") == 0 || strcmp(mnem, "neg") == 0) {
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0xF7);
            db_u8(code, (uint8_t)(0xC0 | ((strcmp(mnem, "neg") == 0 ? 3 : 2) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "inc") == 0 || strcmp(mnem, "dec") == 0) {
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0xFF);
            db_u8(code, (uint8_t)(0xC0 | ((strcmp(mnem, "dec") == 0 ? 1 : 0) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "bswap") == 0) {
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0x0F);
            db_u8(code, (uint8_t)(0xC8 + (r1 & 7)));
            return true;
        }
        goto unsupported;
    }

    /* Two-operand GPR, GPR */
    if (r1 >= 0 && r2 >= 0 && w1 == w2) {
        if (strcmp(mnem, "mov") == 0) {
            asm_emit_rex(code, w1, r2, r1);
            db_u8(code, 0x89); db_u8(code, (uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "xchg") == 0) {
            asm_emit_rex(code, w1, r2, r1);
            db_u8(code, 0x87); db_u8(code, (uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "test") == 0) {
            asm_emit_rex(code, w1, r2, r1);
            db_u8(code, 0x85); db_u8(code, (uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "imul") == 0) {
            asm_emit_rex(code, w1, r1, r2);
            db_u8(code, 0x0F); db_u8(code, 0xAF);
            db_u8(code, (uint8_t)(0xC0 | ((r1 & 7) << 3) | (r2 & 7)));
            return true;
        }
        uint8_t alu_op = 0xFF;
        if (strcmp(mnem, "add") == 0)      alu_op = 0x01;
        else if (strcmp(mnem, "or") == 0)  alu_op = 0x09;
        else if (strcmp(mnem, "and") == 0) alu_op = 0x21;
        else if (strcmp(mnem, "sub") == 0) alu_op = 0x29;
        else if (strcmp(mnem, "xor") == 0) alu_op = 0x31;
        else if (strcmp(mnem, "cmp") == 0) alu_op = 0x39;
        if (alu_op != 0xFF) {
            asm_emit_rex(code, w1, r2, r1);
            db_u8(code, alu_op); db_u8(code, (uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
            return true;
        }
        goto unsupported;
    }

    /* Shift by cl */
    if (r1 >= 0 && strcmp(op2, "cl") == 0 && (strcmp(mnem, "shl") == 0 || strcmp(mnem, "shr") == 0 || strcmp(mnem, "sar") == 0)) {
        int ext = strcmp(mnem, "shl") == 0 ? 4 : strcmp(mnem, "shr") == 0 ? 5 : 7;
        asm_emit_rex(code, w1, 0, r1);
        db_u8(code, 0xD3); db_u8(code, (uint8_t)(0xC0 | (ext << 3) | (r1 & 7)));
        return true;
    }

    /* Two-operand GPR, imm */
    if (r1 >= 0 && has_imm2) {
        if (strcmp(mnem, "mov") == 0) {
            if (!w1) {
                if (r1 & 8) db_u8(code, 0x41);
                db_u8(code, (uint8_t)(0xB8 + (r1 & 7)));
                db_u32(code, (uint32_t)imm);
            } else if (imm == 0) {
                asm_emit_rex(code, false, r1, r1);
                db_u8(code, 0x31); db_u8(code, (uint8_t)(0xC0 | ((r1 & 7) << 3) | (r1 & 7)));
            } else {
                asm_emit_rex(code, true, 0, r1);
                db_u8(code, (uint8_t)(0xB8 + (r1 & 7)));
                db_u64(code, imm);
            }
            return true;
        }
        if (strcmp(mnem, "shl") == 0 || strcmp(mnem, "shr") == 0 || strcmp(mnem, "sar") == 0) {
            int ext = strcmp(mnem, "shl") == 0 ? 4 : strcmp(mnem, "shr") == 0 ? 5 : 7;
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0xC1); db_u8(code, (uint8_t)(0xC0 | (ext << 3) | (r1 & 7)));
            db_u8(code, (uint8_t)imm);
            return true;
        }
        int ext = -1;
        if (strcmp(mnem, "add") == 0)      ext = 0;
        else if (strcmp(mnem, "or") == 0)  ext = 1;
        else if (strcmp(mnem, "and") == 0) ext = 4;
        else if (strcmp(mnem, "sub") == 0) ext = 5;
        else if (strcmp(mnem, "xor") == 0) ext = 6;
        else if (strcmp(mnem, "cmp") == 0) ext = 7;
        if (ext >= 0) {
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0x81); db_u8(code, (uint8_t)(0xC0 | (ext << 3) | (r1 & 7)));
            db_u32(code, (uint32_t)imm);
            return true;
        }
    }
unsupported:
    {
        SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
        if (diags) diag_error(diags, 52, sp, str_view("", 0),
                              "--direct mini-assembler belum mendukung instruksi: %s", buf);
        return false;
    }
}

static bool emit_asm_block(DirectBin *code, StrView raw, DiagList *diags) {
    size_t p = 0;
    while (p < raw.len) {
        size_t s = p;
        while (p < raw.len && raw.data[p] != '\n' && raw.data[p] != ';') p++;
        if (!emit_asm_line(code, raw.data + s, p - s, diags)) return false;
        if (p < raw.len) p++;
    }
    return true;
}


void emit_fmt_stubs(DirectBin *c, FixList *fixes, FmtStubOffs *out) {
    /* All stubs use internal (rcx, rdx) -> rax convention and only volatile regs. */
    out->begin_off = c->len;
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_FMT_POS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4D\x8B\x08", 3);             /* mov r9, [r8] */
    db_bytes(c, "\x49\x81\xF9\x00\x30\x00\x00", 7); /* cmp r9, 12288 */
    size_t beg_ok = db_jcc_rel32(c, 0x86);      /* jbe ok */
    db_bytes(c, "\x45\x31\xC9", 3);             /* xor r9d, r9d */
    db_bytes(c, "\x4D\x89\x08", 3);             /* mov [r8], r9 */
    db_patch_here(c, beg_ok);
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_FMT_BUF, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4B\x8D\x04\x08", 4);         /* lea rax, [r8 + r9] */
    db_u8(c, 0xC3);                             /* ret */

    out->str_off = c->len;
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_FMT_BUF, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x1D", 3); fix_push(fixes, FIX_LEA_FMT_POS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4D\x8B\x0B", 3);             /* mov r9, [r11] */
    db_bytes(c, "\x31\xC0", 2);                 /* xor eax, eax */
    size_t cp_loop = c->len;
    db_bytes(c, "\x48\x85\xD2", 3);             /* test rdx, rdx */
    size_t cp_done1 = db_jcc_rel32(c, 0x84);    /* jz done */
    db_bytes(c, "\x49\x81\xF9\xFF\x3F\x00\x00", 7); /* cmp r9, 16383 */
    size_t cp_done2 = db_jcc_rel32(c, 0x83);    /* jae done */
    db_bytes(c, "\x44\x8A\x11", 3);             /* mov r10b, [rcx] */
    db_bytes(c, "\x47\x88\x14\x08", 4);         /* mov [r8 + r9], r10b */
    db_bytes(c, "\x48\xFF\xC1", 3);             /* inc rcx */
    db_bytes(c, "\x49\xFF\xC1", 3);             /* inc r9 */
    db_bytes(c, "\x48\xFF\xC0", 3);             /* inc rax */
    db_bytes(c, "\x48\xFF\xCA", 3);             /* dec rdx */
    db_jmp_to(c, cp_loop);
    db_patch_here(c, cp_done1);
    db_patch_here(c, cp_done2);
    db_bytes(c, "\x4D\x89\x0B", 3);             /* mov [r11], r9 */
    db_u8(c, 0xC3);

    out->int_off = c->len;
    db_bytes(c, "\x48\x83\xFA\x02", 4);         /* cmp rdx, 2 */
    size_t num_lbl = db_jcc_rel32(c, 0x85);     /* jne num */
    db_bytes(c, "\x48\x85\xC9", 3);             /* test rcx, rcx */
    size_t bf_lbl = db_jcc_rel32(c, 0x84);      /* jz bool_f */
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_RT_TRUE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xBA\x04\x00\x00\x00", 5);     /* mov edx, 4 */
    db_jmp_to(c, out->str_off);
    db_patch_here(c, bf_lbl);
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_RT_FALSE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xBA\x05\x00\x00\x00", 5);     /* mov edx, 5 */
    db_jmp_to(c, out->str_off);
    db_patch_here(c, num_lbl);
    db_bytes(c, "\x48\x83\xEC\x28", 4);         /* sub rsp, 40 */
    db_bytes(c, "\x45\x31\xDB", 3);             /* xor r11d, r11d */
    db_bytes(c, "\x48\x83\xFA\x01", 4);         /* cmp rdx, 1 */
    size_t u1 = db_jcc_rel32(c, 0x85);          /* jne unsigned */
    db_bytes(c, "\x48\x85\xC9", 3);             /* test rcx, rcx */
    size_t u2 = db_jcc_rel32(c, 0x89);          /* jns unsigned */
    db_bytes(c, "\x41\xBB\x01\x00\x00\x00", 6); /* mov r11d, 1 */
    db_bytes(c, "\x48\xF7\xD9", 3);             /* neg rcx */
    db_patch_here(c, u1);
    db_patch_here(c, u2);
    db_bytes(c, "\x4C\x8D\x4C\x24\x20", 5);     /* lea r9, [rsp + 32] */
    db_bytes(c, "\x48\x89\xC8", 3);             /* mov rax, rcx */
    db_bytes(c, "\x41\xBA\x0A\x00\x00\x00", 6); /* mov r10d, 10 */
    db_bytes(c, "\x48\x85\xC0", 3);             /* test rax, rax */
    size_t dl_j = db_jcc_rel32(c, 0x85);        /* jnz dig_loop */
    db_bytes(c, "\x49\xFF\xC9", 3);             /* dec r9 */
    db_bytes(c, "\x41\xC6\x01\x30", 4);         /* mov byte [r9], '0' */
    size_t sign_j0 = db_jmp_rel32(c);           /* jmp sign */
    size_t dig_loop = c->len;
    db_patch_here(c, dl_j);
    db_bytes(c, "\x48\x85\xC0", 3);             /* test rax, rax */
    size_t sign_j1 = db_jcc_rel32(c, 0x84);     /* jz sign */
    db_bytes(c, "\x31\xD2", 2);                 /* xor edx, edx */
    db_bytes(c, "\x49\xF7\xF2", 3);             /* div r10 */
    db_bytes(c, "\x80\xC2\x30", 3);             /* add dl, '0' */
    db_bytes(c, "\x49\xFF\xC9", 3);             /* dec r9 */
    db_bytes(c, "\x41\x88\x11", 3);             /* mov [r9], dl */
    db_jmp_to(c, dig_loop);
    db_patch_here(c, sign_j0);
    db_patch_here(c, sign_j1);
    db_bytes(c, "\x45\x85\xDB", 3);             /* test r11d, r11d */
    size_t emit_n = db_jcc_rel32(c, 0x84);      /* jz emit_num */
    db_bytes(c, "\x49\xFF\xC9", 3);             /* dec r9 */
    db_bytes(c, "\x41\xC6\x01\x2D", 4);         /* mov byte [r9], '-' */
    db_patch_here(c, emit_n);
    db_bytes(c, "\x4C\x89\xC9", 3);             /* mov rcx, r9 */
    db_bytes(c, "\x48\x8D\x54\x24\x20", 5);     /* lea rdx, [rsp + 32] */
    db_bytes(c, "\x4C\x29\xCA", 3);             /* sub rdx, r9 */
    db_call_to(c, out->str_off);
    db_bytes(c, "\x48\x83\xC4\x28", 4);         /* add rsp, 40 */
    db_u8(c, 0xC3);

    out->fin_off = c->len;
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_FMT_BUF, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x1D", 3); fix_push(fixes, FIX_LEA_FMT_POS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4D\x8B\x0B", 3);             /* mov r9, [r11] */
    db_bytes(c, "\x49\x81\xF9\xFF\x3F\x00\x00", 7); /* cmp r9, 16383 */
    size_t fd = db_jcc_rel32(c, 0x87);          /* ja done */
    db_bytes(c, "\x43\xC6\x04\x08\x00", 5);     /* mov byte [r8 + r9], 0 */
    db_bytes(c, "\x49\xFF\xC1", 3);             /* inc r9 */
    db_bytes(c, "\x4D\x89\x0B", 3);             /* mov [r11], r9 */
    db_patch_here(c, fd);
    db_u8(c, 0xC3);
}

void line_push(LineList *ll, size_t off, uint32_t line) {
    if (!ll || line == 0) return;
    if (ll->count > 0 && ll->items[ll->count - 1u].line == line) return;
    if (ll->count > 0 && ll->items[ll->count - 1u].off == off) {
        ll->items[ll->count - 1u].line = line;
        return;
    }
    if (ll->count == ll->cap) {
        size_t nc = ll->cap ? ll->cap * 2u : 64u;
        LineEntry *g = (LineEntry *)realloc(ll->items, nc * sizeof(LineEntry));
        if (!g) return;
        ll->items = g; ll->cap = nc;
    }
    ll->items[ll->count].off = off;
    ll->items[ll->count].line = line;
    ll->count++;
}

bool emit_direct_code(
    const IrModule *mod,
    bool is_win,
    uint32_t opt_level,
    DirectBin *code,
    FixList *fixes,
    size_t *fn_offs,
    size_t **label_offs_out,
    LineList *lines_out,
    DiagList *diags
) {
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        label_offs_out[fi] = (size_t *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(size_t));
        if (!label_offs_out[fi]) return false;

        size_t *offs = (size_t *)calloc(fn->slot_count ? fn->slot_count : 1u, sizeof(size_t));
        if (!offs) return false;
        bool has_asm = false;
        for (uint32_t i = 0; i < fn->instr_count; i++) if (fn->instrs[i].op == IR_ASM) { has_asm = true; break; }
        RegAllocResult ra; memset(&ra, 0, sizeof(ra));
        RegAllocResult xra; memset(&xra, 0, sizeof(xra));
        if (opt_level >= 1u && !has_asm) {
            regalloc_linear_scan_x64_full(fn, &ra);
            regalloc_linear_scan_xmm(fn, &xra);
        }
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
        size_t ra_save_off[5]; memset(ra_save_off, 0, sizeof(ra_save_off));
        for (uint32_t r = 0; r < CZ_REGALLOC_X64_REGS; r++) {
            if (ra.used_reg[r]) { local_b = align_up(local_b, 8u) + 8u; ra_save_off[r] = local_b; }
        }
        size_t xra_save_off[8]; memset(xra_save_off, 0, sizeof(xra_save_off));
        if (is_win) {
            for (uint32_t r = 0; r < CZ_REGALLOC_X64_XMM_REGS; r++) {
                if (xra.used_reg[r]) { local_b = align_up(local_b, 8u) + 8u; xra_save_off[r] = local_b; }
            }
        }
        dra_bind(fn, &ra, offs);
        dxra_bind(fn, &xra, offs);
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
        if (is_win && frame_sz >= 4096u) {
            uint32_t pages = (uint32_t)(frame_sz / 4096u);
            uint32_t rem = (uint32_t)(frame_sz % 4096u);
            db_bytes(code, "\x41\xBB", 2); db_u32(code, pages); /* mov r11d, pages */
            size_t pl = code->len;
            db_bytes(code, "\x48\x81\xEC\x00\x10\x00\x00", 7); /* sub rsp, 4096 */
            db_bytes(code, "\x48\x85\x04\x24", 4);             /* test [rsp], rax */
            db_bytes(code, "\x41\xFF\xCB", 3);                 /* dec r11d */
            db_u8(code, 0x0F); db_u8(code, 0x85);
            db_u32(code, (uint32_t)(int32_t)((int64_t)pl - (int64_t)(code->len + 4u)));
            if (rem > 0) { db_bytes(code, "\x48\x81\xEC", 3); db_u32(code, rem); }
        } else if (frame_sz > 0) {
            db_u8(code, 0x48); db_u8(code, 0x81); db_u8(code, 0xEC); db_u32(code, (uint32_t)frame_sz);
        }
        for (uint32_t r = 0; r < CZ_REGALLOC_X64_REGS; r++) {
            if (!ra.used_reg[r]) continue;
            uint8_t pr = X64_RA_ENC[r];
            db_u8(code, (uint8_t)(0x48u | ((pr >> 3) ? 4u : 0u)));
            db_u8(code, 0x89u);
            db_u8(code, (uint8_t)(0x85u | ((pr & 7u) << 3)));
            db_u32(code, (uint32_t)(-(int32_t)ra_save_off[r]));
        }
        if (is_win) {
            for (uint32_t r = 0; r < CZ_REGALLOC_X64_XMM_REGS; r++) {
                if (!xra.used_reg[r]) continue;
                db_u8(code, 0xF2); db_u8(code, 0x44); db_u8(code, 0x0F); db_u8(code, 0x11);
                db_u8(code, (uint8_t)(0x85u | (r << 3)));
                db_u32(code, (uint32_t)(-(int32_t)xra_save_off[r]));
            }
        }

        /* Save incoming params with strict ABI parity (Win64 positional; SysV separate GPR & XMM counters).
         * Snapshot GPR/XMM params into temp registers/stack first so em_copy_mem (clobbering rax/rcx/r10)
         * never corrupts later register params! */
        uint32_t p_gpr = 0;
        uint32_t p_xmm = 0;
        uint32_t p_stk = 0;
        if (has_sret) {
            if (is_win) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0x8D); }
            else        { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xBD); }
            db_u32(code, (uint32_t)(-(int32_t)sret_off));
            p_gpr = 1;
        }
        /* First pass: spill all incoming GPR/XMM register params straight into their home slots (or temp). */
        size_t param_tmp_off[16]; memset(param_tmp_off, 0, sizeof(param_tmp_off));
        uint32_t ind_cnt = 0;
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            if (!fn->slots[s].is_param) continue;
            bool is_ind = type_needs_indirect_abi(fn->slots[s].type);
            if (is_ind && ind_cnt < 16u) {
                /* Wait: allocate space before frame? Easier: push incoming regs around copy! */
                ind_cnt++;
            }
        }
        if (ind_cnt > 0) {
            if (is_win) { db_bytes(code, "\x41\x51\x41\x50\x52\x51", 6); } /* push r9,r8,rdx,rcx */
            else        { db_bytes(code, "\x41\x51\x41\x50\x51\x52\x56\x57", 8); } /* push r9,r8,rcx,rdx,rsi,rdi */
        }
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            if (!fn->slots[s].is_param) continue;
            bool is_ind = type_needs_indirect_abi(fn->slots[s].type);
            bool is_fp = !is_ind && type_is_float(fn->slots[s].type);
            if (is_fp) {
                uint32_t xi = is_win ? p_gpr++ : p_xmm++;
                bool f32 = (fn->slots[s].type->kind == TY_F32);
                uint32_t xmm_max = is_win ? 4u : 8u;
                if (xi < xmm_max) {
                    if (xi < 8u) {
                        db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x0F); db_u8(code, 0x11);
                        db_u8(code, (uint8_t)(0x85u | (xi << 3)));
                        db_u32(code, (uint32_t)(-(int32_t)offs[s]));
                    }
                } else {
                    uint32_t stk_off = is_win ? (48u + (xi - 4u) * 8u) : (16u + (p_stk++) * 8u);
                    db_u8(code, 0x48); db_u8(code, 0x8B); db_u8(code, 0x85); db_u32(code, stk_off);
                    em_store_rax_rbp(code, fn->slots[s].type, offs[s]);
                }
                continue;
            }
            uint32_t gi = p_gpr++;
            if (ind_cnt > 0 && gi < (is_win ? 4u : 6u)) {
                db_bytes(code, "\x48\x8B\x44\x24", 4); db_u8(code, (uint8_t)(gi * 8u));
            } else if (is_win) {
                if (gi == 0)      { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC8); }
                else if (gi == 1) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xD0); }
                else if (gi == 2) { db_u8(code, 0x4C); db_u8(code, 0x89); db_u8(code, 0xC0); }
                else if (gi == 3) { db_u8(code, 0x4C); db_u8(code, 0x89); db_u8(code, 0xC8); }
                else {
                    uint32_t stk_off = 48u + (gi - 4u) * 8u;
                    db_u8(code, 0x48); db_u8(code, 0x8B); db_u8(code, 0x85); db_u32(code, stk_off);
                }
            } else {
                if (gi == 0)      { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xF8); }
                else if (gi == 1) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xF0); }
                else if (gi == 2) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xD0); }
                else if (gi == 3) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC8); }
                else if (gi == 4) { db_u8(code, 0x4C); db_u8(code, 0x89); db_u8(code, 0xC0); }
                else if (gi == 5) { db_u8(code, 0x4C); db_u8(code, 0x89); db_u8(code, 0xC8); }
                else {
                    uint32_t stk_off = 16u + (p_stk++) * 8u;
                    db_u8(code, 0x48); db_u8(code, 0x8B); db_u8(code, 0x85); db_u32(code, stk_off);
                }
            }
            if (is_ind) {
                db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC1);
                em_lea_rax_rbp(code, offs[s]);
                db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC2);
                em_copy_mem_ptrs_r10_rcx(code, fn->slots[s].type->size);
            } else {
                em_store_rax_rbp(code, fn->slots[s].type, offs[s]);
            }
        }
        if (ind_cnt > 0) {
            db_bytes(code, "\x48\x83\xC4", 3); db_u8(code, is_win ? 32u : 48u);
        }
        (void)param_tmp_off;

        uint32_t epi_label = fn->label_count; /* synthetic epilogue label handled via list */
        size_t *ret_jmps = NULL;
        size_t ret_jmp_cnt = 0, ret_jmp_cap = 0;
        (void)epi_label;

        bool *slot_const_ok = NULL;
        uint64_t *slot_const_v = NULL;
        uint32_t *slot_uses = NULL;
        uint32_t *slot_nonimm_uses = NULL;
        bool *slot_addr = NULL;
        if (opt_level >= 1u && fn->slot_count > 0) {
            uint32_t *defs = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
            slot_addr = (bool *)calloc(fn->slot_count, sizeof(bool));
            slot_uses = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
            slot_nonimm_uses = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
            slot_const_ok = (bool *)calloc(fn->slot_count, sizeof(bool));
            slot_const_v = (uint64_t *)calloc(fn->slot_count, sizeof(uint64_t));
            if (defs && slot_addr && slot_uses && slot_nonimm_uses && slot_const_ok && slot_const_v) {
                for (uint32_t i = 0; i < fn->instr_count; i++) {
                    const IrInstr *in2 = &fn->instrs[i];
                    if (in2->op == IR_ADDR_OF && in2->a >= 0 && (uint32_t)in2->a < fn->slot_count) slot_addr[in2->a] = true;
                    if (in2->dst >= 0 && (uint32_t)in2->dst < fn->slot_count) defs[in2->dst]++;
                }
                for (uint32_t i = 0; i < fn->instr_count; i++) {
                    const IrInstr *in2 = &fn->instrs[i];
                    if ((in2->op == IR_CONST_INT || in2->op == IR_CONST_BOOL) && in2->dst >= 0 &&
                        (uint32_t)in2->dst < fn->slot_count && defs[in2->dst] == 1u &&
                        !slot_addr[in2->dst] && !fn->slots[in2->dst].is_param) {
                        slot_const_ok[in2->dst] = true;
                        slot_const_v[in2->dst] = in2->imm_u64;
                    }
                }
                for (uint32_t i = 0; i < fn->instr_count; i++) {
                    const IrInstr *in2 = &fn->instrs[i];
                    if (in2->a >= 0 && (uint32_t)in2->a < fn->slot_count) {
                        slot_uses[in2->a]++;
                        slot_nonimm_uses[in2->a]++;
                    }
                    if (in2->b >= 0 && (uint32_t)in2->b < fn->slot_count) {
                        slot_uses[in2->b]++;
                        if (!can_fold_b_imm(in2, slot_const_ok, slot_const_v, fn->slot_count)) {
                            slot_nonimm_uses[in2->b]++;
                        }
                    }
                    if (in2->op == IR_CALL || in2->op == IR_EXTERN_CALL || in2->op == IR_ATOMIC_CAS) {
                        for (uint32_t k = 0; k < in2->arg_count; k++) {
                            if (in2->args[k] >= 0 && (uint32_t)in2->args[k] < fn->slot_count) {
                                slot_uses[in2->args[k]]++;
                                slot_nonimm_uses[in2->args[k]]++;
                            }
                        }
                    }
                    if ((in2->op == IR_ZERO_MEM || in2->op == IR_FMT_APPEND_STR ||
                         in2->op == IR_FMT_APPEND_INT || in2->op == IR_FMT_FINISH) &&
                        in2->dst >= 0 && (uint32_t)in2->dst < fn->slot_count) {
                        slot_uses[in2->dst]++;
                        slot_nonimm_uses[in2->dst]++;
                    }
                }
            }
            free(defs);
        }

        if (lines_out && fn->instr_count > 0 && fn->instrs[0].line > 0) {
            line_push(lines_out, fn_offs[fi], fn->instrs[0].line);
        }
        size_t rax_hot = 0; const Type *rax_ty = NULL;
        size_t xmm0_hot = 0; const Type *xmm0_ty = NULL;
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            size_t p_rax = (opt_level >= 1u) ? rax_hot : 0u;
            const Type *p_rax_ty = rax_ty;
            size_t p_xmm0 = (opt_level >= 1u) ? xmm0_hot : 0u;
            const Type *p_xmm0_ty = xmm0_ty;
            rax_hot = 0; rax_ty = NULL;
            xmm0_hot = 0; xmm0_ty = NULL;
            if (lines_out && ins->op != IR_NOP && ins->op != IR_LABEL && ins->line > 0) {
                line_push(lines_out, code->len, ins->line);
            }
            switch (ins->op) {
                case IR_NOP:
                    rax_hot = p_rax; rax_ty = p_rax_ty;
                    xmm0_hot = p_xmm0; xmm0_ty = p_xmm0_ty;
                    break;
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
                    if (p_rax != offs[ins->a] || p_rax_ty != fn->slots[ins->a].type) {
                        em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    }
                    db_u8(code, 0x48); db_u8(code, 0x85); db_u8(code, 0xC0); /* test rax, rax */
                    db_u8(code, 0x0F); db_u8(code, (ins->op == IR_JMP_IF) ? 0x85 : 0x84);
                    fix_push(fixes, FIX_JMP_LABEL, code->len, code->len + 4u, fi, ins->label_id);
                    db_u32(code, 0);
                    break;
                case IR_CONST_INT:
                case IR_CONST_BOOL:
                    if (slot_const_ok && slot_nonimm_uses && ins->dst >= 0 &&
                        (uint32_t)ins->dst < fn->slot_count && slot_const_ok[ins->dst] &&
                        slot_nonimm_uses[ins->dst] == 0u) {
                        rax_hot = p_rax; rax_ty = p_rax_ty;
                        xmm0_hot = p_xmm0; xmm0_ty = p_xmm0_ty;
                        break; /* Every use folded directly into imm8/imm32/shift/mask. */
                    }
                    em_mov_rax_imm64(code, ins->imm_u64);
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    if (imm_is_canon(ins->imm_u64, ins->type)) {
                        rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    }
                    break;
                case IR_CONST_FLOAT: {
                    int8_t xr = dxra_find(offs[ins->dst]);
                    em_mov_rax_imm64(code, ins->imm_u64);
                    if (xr >= 0 && xr < 8) {
                        db_u8(code, 0x66); db_u8(code, 0x4C); db_u8(code, 0x0F); db_u8(code, 0x6E);
                        db_u8(code, (uint8_t)(0xC0u | ((uint8_t)xr << 3))); /* movq xmm(8+xr), rax */
                    } else {
                        em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    }
                    break;
                }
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
                    if (sz > 64u) {
                        db_u8(code, 0x57); /* push rdi */
                        db_u8(code, 0x48); db_u8(code, 0x8D); db_u8(code, 0xBD); /* lea rdi, [rbp - off] */
                        db_u32(code, (uint32_t)(-(int32_t)offs[ins->dst]));
                        db_u8(code, 0x31); db_u8(code, 0xC0); /* xor eax, eax */
                        db_u8(code, 0xFC); /* cld */
                        uint32_t qw = sz / 8u;
                        if (qw > 0u) {
                            db_u8(code, 0xB9); db_u32(code, qw); /* mov ecx, qw */
                            db_u8(code, 0xF3); db_u8(code, 0x48); db_u8(code, 0xAB); /* rep stosq */
                        }
                        uint32_t rem = sz & 7u;
                        for (uint32_t r = 0; r < rem; r++) db_u8(code, 0xAA); /* stosb */
                        db_u8(code, 0x5F); /* pop rdi */
                        break;
                    }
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
                    else if (ins->type && type_is_float(ins->type) &&
                             (dxra_find(offs[ins->dst]) >= 0 || dxra_find(offs[ins->a]) >= 0)) {
                        int8_t xd = dxra_find(offs[ins->dst]);
                        int8_t xa = dxra_find(offs[ins->a]);
                        if (xd >= 0 && xd == xa) { xmm0_hot = p_xmm0; xmm0_ty = p_xmm0_ty; break; }
                        if (p_xmm0 != offs[ins->a] || p_xmm0_ty != fn->slots[ins->a].type) {
                            em_load_xmm0_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                        }
                        em_store_xmm0_rbp(code, ins->type, offs[ins->dst]);
                        xmm0_hot = offs[ins->dst]; xmm0_ty = ins->type;
                    } else {
                        int8_t rd = dra_find(offs[ins->dst]);
                        int8_t ra_s = dra_find(offs[ins->a]);
                        if (rd >= 0 && rd == ra_s && fn->slots[ins->a].type == ins->type) { rax_hot = p_rax; rax_ty = p_rax_ty; break; }
                        if (p_rax != offs[ins->a] || p_rax_ty != fn->slots[ins->a].type) {
                            em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                        }
                        em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                        if (dra_find(offs[ins->dst]) >= 0 || fn->slots[ins->a].type == ins->type) {
                            rax_hot = offs[ins->dst]; rax_ty = ins->type;
                        }
                    }
                    break;
                case IR_ADDR_OF:
                    em_lea_rax_rbp(code, offs[ins->a]);
                    em_store_rax_rbp_raw(code, NULL, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = NULL;
                    break;
                case IR_FIELD_PTR:
                    if (p_rax != offs[ins->a] || p_rax_ty != NULL) {
                        em_load_rax_rbp(code, NULL, offs[ins->a]);
                    }
                    if (ins->imm_u64 > 0 && ins->imm_u64 <= 127ULL) {
                        db_u8(code, 0x48); db_u8(code, 0x83); db_u8(code, 0xC0); db_u8(code, (uint8_t)ins->imm_u64);
                    } else if (ins->imm_u64 > 0 && ins->imm_u64 <= 0x7FFFFFFFULL) {
                        db_u8(code, 0x48); db_u8(code, 0x81); db_u8(code, 0xC0); db_u32(code, (uint32_t)ins->imm_u64);
                    } else if (ins->imm_u64 > 0) {
                        em_mov_rcx_imm64(code, ins->imm_u64);
                        db_u8(code, 0x48); db_u8(code, 0x01); db_u8(code, 0xC8); /* add rax, rcx */
                    }
                    em_store_rax_rbp_raw(code, NULL, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = NULL;
                    break;
                case IR_INDEX_PTR:
                    if (ins->imm_u64 == 0u) {
                        if (p_rax != offs[ins->a] || p_rax_ty != NULL) em_load_rax_rbp(code, NULL, offs[ins->a]);
                    } else if (ins->imm_u64 == 1u || ins->imm_u64 == 2u || ins->imm_u64 == 4u || ins->imm_u64 == 8u) {
                        uint8_t sc = (ins->imm_u64 == 1u) ? 0u : (ins->imm_u64 == 2u) ? 1u : (ins->imm_u64 == 4u) ? 2u : 3u;
                        if (p_rax != offs[ins->b] || p_rax_ty != fn->slots[ins->b].type) {
                            em_load_rax_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                        }
                        em_load_rcx_keep_rax(code, offs[ins->a]);
                        db_u8(code, 0x48); db_u8(code, 0x8D); db_u8(code, 0x04);
                        db_u8(code, (uint8_t)((sc << 6) | 0x01u)); /* lea rax, [rcx + rax*scale] */
                    } else {
                        if (p_rax != offs[ins->b] || p_rax_ty != fn->slots[ins->b].type) {
                            em_load_rax_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                        }
                        em_mov_rcx_imm64(code, ins->imm_u64);
                        db_u8(code, 0x48); db_u8(code, 0x0F); db_u8(code, 0xAF); db_u8(code, 0xC1); /* imul rax, rcx */
                        em_load_rcx_keep_rax(code, offs[ins->a]);
                        db_u8(code, 0x48); db_u8(code, 0x01); db_u8(code, 0xC8); /* add rax, rcx */
                    }
                    em_store_rax_rbp_raw(code, NULL, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = NULL;
                    break;
                case IR_FENCE:
                    db_bytes(code, "\x0F\xAE\xF0", 3); /* mfence */
                    break;
                case IR_TRAP:
                    db_bytes(code, "\x0F\x0B", 2); /* ud2 */
                    break;
                case IR_ATOMIC_LOAD:
                    em_load_rcx_keep_rax(code, offs[ins->a]);
                    em_load_rax_from_rcx(code, ins->type);
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    break;
                case IR_ATOMIC_STORE: {
                    bool is64 = (ins->src_type && ins->src_type->size == 8u);
                    em_load_rax_rbp(code, ins->src_type, offs[ins->b]);
                    em_load_rcx_keep_rax(code, offs[ins->a]);
                    if (is64) db_u8(code, 0x48u);
                    db_bytes(code, "\x87\x01", 2); /* xchg [rcx], eax/rax */
                    break;
                }
                case IR_ATOMIC_FAA: {
                    bool is64 = (ins->type && ins->type->size == 8u);
                    em_load_rax_rbp(code, ins->type, offs[ins->b]);
                    em_load_rcx_keep_rax(code, offs[ins->a]);
                    db_u8(code, 0xF0u);
                    if (is64) db_u8(code, 0x48u);
                    db_bytes(code, "\x0F\xC1\x01", 3); /* lock xadd [rcx], eax/rax */
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_ATOMIC_CAS: {
                    bool is64 = (ins->type && ins->type->size == 8u);
                    em_load_rax_rbp(code, NULL, offs[ins->a]);
                    db_bytes(code, "\x49\x89\xC2", 3); /* mov r10, rax (ptr) */
                    em_load_rax_rbp(code, ins->type, offs[ins->args[0]]);
                    db_bytes(code, "\x48\x89\xC1", 3); /* mov rcx, rax (desired) */
                    em_load_rax_rbp(code, ins->type, offs[ins->b]); /* rax = expected */
                    db_u8(code, 0xF0u);
                    db_u8(code, is64 ? 0x49u : 0x41u);
                    db_bytes(code, "\x0F\xB1\x0A", 3); /* lock cmpxchg [r10], ecx/rcx */
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_LOAD:
                    if (p_rax == offs[ins->a] && p_rax_ty == NULL) {
                        db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC1); /* mov rcx, rax */
                    } else {
                        em_load_rcx_keep_rax(code, offs[ins->a]);
                    }
                    if (type_is_aggregate(ins->type)) {
                        em_lea_rax_rbp(code, offs[ins->dst]);
                        db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC2);
                        em_copy_mem_ptrs_r10_rcx(code, ins->type->size);
                    } else if (ins->type && type_is_float(ins->type) && dxra_find(offs[ins->dst]) >= 0) {
                        bool f32 = (ins->type->kind == TY_F32);
                        db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x0F); db_u8(code, 0x10); db_u8(code, 0x01); /* movss/sd xmm0, [rcx] */
                        em_store_xmm0_rbp(code, ins->type, offs[ins->dst]);
                        xmm0_hot = offs[ins->dst]; xmm0_ty = ins->type;
                    } else {
                        em_load_rax_from_rcx(code, ins->type);
                        em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                        rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    }
                    break;
                case IR_STORE:
                    if (type_is_aggregate(ins->src_type)) {
                        em_load_rax_rbp(code, NULL, offs[ins->a]);
                        db_u8(code, 0x49); db_u8(code, 0x89); db_u8(code, 0xC2); /* mov r10, dst */
                        em_lea_rcx_rbp(code, offs[ins->b]);
                        em_copy_mem_ptrs_r10_rcx(code, ins->src_type->size);
                    } else if (ins->src_type && type_is_float(ins->src_type) && dxra_find(offs[ins->b]) >= 0) {
                        bool f32 = (ins->src_type->kind == TY_F32);
                        em_load_xmm0_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                        em_load_rcx_keep_rax(code, offs[ins->a]);
                        db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x0F); db_u8(code, 0x11); db_u8(code, 0x01); /* movss/sd [rcx], xmm0 */
                    } else {
                        em_load_rax_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                        em_load_rcx_keep_rax(code, offs[ins->a]);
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
                    if (p_rax != offs[ins->a] || p_rax_ty != fn->slots[ins->a].type) {
                        em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    }
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    break;
                case IR_NEG:
                    if (p_rax != offs[ins->a] || p_rax_ty != fn->slots[ins->a].type) {
                        em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    }
                    db_u8(code, 0x48); db_u8(code, 0xF7); db_u8(code, 0xD8); /* neg rax */
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    break;
                case IR_NOT:
                    if (p_rax != offs[ins->a] || p_rax_ty != fn->slots[ins->a].type) {
                        em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    }
                    if (ins->type && ins->type->kind == TY_BOOL) { db_u8(code, 0x83); db_u8(code, 0xF0); db_u8(code, 0x01); }
                    else { db_u8(code, 0x48); db_u8(code, 0xF7); db_u8(code, 0xD0); em_narrow_rax(code, ins->type); }
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    break;
                case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR: {
                    int8_t rd_ip = (ins->type && ins->type->size == 8u && !type_is_float(ins->type)) ? dra_find(offs[ins->dst]) : -1;
                    if (ins->op != IR_MUL && rd_ip >= 0 && rd_ip < 8 && ins->dst == ins->a) {
                        uint8_t pr = X64_RA_ENC[rd_ip];
                        if (slot_const_ok && ins->b >= 0 && slot_const_ok[ins->b] &&
                            (uint64_t)(int64_t)(int32_t)slot_const_v[ins->b] == slot_const_v[ins->b]) {
                            int32_t iv = (int32_t)slot_const_v[ins->b];
                            uint8_t ext = (uint8_t)(((ins->op == IR_ADD) ? 0xC0u : (ins->op == IR_SUB) ? 0xE8u :
                                          (ins->op == IR_AND) ? 0xE0u : (ins->op == IR_OR)  ? 0xC8u : 0xF0u) | (pr & 7u));
                            db_u8(code, (uint8_t)(0x48u | ((pr >> 3) ? 1u : 0u)));
                            if (iv >= -128 && iv <= 127) { db_u8(code, 0x83); db_u8(code, ext); db_u8(code, (uint8_t)(int8_t)iv); }
                            else                         { db_u8(code, 0x81); db_u8(code, ext); db_u32(code, (uint32_t)iv); }
                            break;
                        }
                        int8_t rb_ip = (ins->b >= 0 && fn->slots[ins->b].type && fn->slots[ins->b].type->size == 8u) ? dra_find(offs[ins->b]) : -1;
                        if (rb_ip >= 0 && rb_ip < 8) {
                            uint8_t pb = X64_RA_ENC[rb_ip];
                            uint8_t opb = (ins->op == IR_ADD) ? 0x01u : (ins->op == IR_SUB) ? 0x29u :
                                          (ins->op == IR_AND) ? 0x21u : (ins->op == IR_OR)  ? 0x09u : 0x31u;
                            db_u8(code, (uint8_t)(0x48u | ((pb >> 3) ? 4u : 0u) | ((pr >> 3) ? 1u : 0u)));
                            db_u8(code, opb);
                            db_u8(code, (uint8_t)(0xC0u | ((pb & 7u) << 3) | (pr & 7u)));
                            break;
                        }
                    }
                    bool folded_imm = false;
                    if (slot_const_ok && ins->b >= 0 && slot_const_ok[ins->b]) {
                        uint64_t cv = slot_const_v[ins->b];
                        if ((uint64_t)(int64_t)(int32_t)cv == cv) {
                            int32_t iv = (int32_t)cv;
                            if (p_rax != offs[ins->a] || p_rax_ty != fn->slots[ins->a].type) {
                                em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                            }
                            if (ins->op == IR_MUL) {
                                if (iv >= -128 && iv <= 127) {
                                    db_u8(code, 0x48); db_u8(code, 0x6B); db_u8(code, 0xC0); db_u8(code, (uint8_t)(int8_t)iv);
                                } else {
                                    db_u8(code, 0x48); db_u8(code, 0x69); db_u8(code, 0xC0); db_u32(code, (uint32_t)iv);
                                }
                            } else {
                                uint8_t ext = (ins->op == IR_ADD) ? 0xC0u : (ins->op == IR_SUB) ? 0xE8u :
                                              (ins->op == IR_AND) ? 0xE0u : (ins->op == IR_OR)  ? 0xC8u : 0xF0u;
                                if (iv >= -128 && iv <= 127) {
                                    db_u8(code, 0x48); db_u8(code, 0x83); db_u8(code, ext); db_u8(code, (uint8_t)(int8_t)iv);
                                } else {
                                    db_u8(code, 0x48); db_u8(code, 0x81); db_u8(code, ext); db_u32(code, (uint32_t)iv);
                                }
                            }
                            folded_imm = true;
                        }
                    }
                    if (!folded_imm) {
                        em_load_rcx_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                        em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                        if (ins->op == IR_ADD)      { db_u8(code, 0x48); db_u8(code, 0x01); db_u8(code, 0xC8); }
                        else if (ins->op == IR_SUB) { db_u8(code, 0x48); db_u8(code, 0x29); db_u8(code, 0xC8); }
                        else if (ins->op == IR_MUL) { db_u8(code, 0x48); db_u8(code, 0x0F); db_u8(code, 0xAF); db_u8(code, 0xC1); }
                        else if (ins->op == IR_AND) { db_u8(code, 0x48); db_u8(code, 0x21); db_u8(code, 0xC8); }
                        else if (ins->op == IR_OR)  { db_u8(code, 0x48); db_u8(code, 0x09); db_u8(code, 0xC8); }
                        else                        { db_u8(code, 0x48); db_u8(code, 0x31); db_u8(code, 0xC8); }
                    }
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    break;
                }
                case IR_DIV: case IR_MOD: {
                    if (can_fold_b_imm(ins, slot_const_ok, slot_const_v, fn->slot_count)) {
                        uint64_t cv = slot_const_v[ins->b];
                        uint32_t sh = 0u;
                        (void)imm_is_pow2_shift(cv, &sh);
                        if (p_rax != offs[ins->a] || p_rax_ty != fn->slots[ins->a].type) {
                            em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                        }
                        if (ins->op == IR_DIV) {
                            if (sh > 0u) { db_u8(code, 0x48); db_u8(code, 0xC1); db_u8(code, 0xE8); db_u8(code, (uint8_t)sh); }
                        } else {
                            uint32_t mask = (uint32_t)(cv - 1u);
                            if (mask == 0u) { db_u8(code, 0x31); db_u8(code, 0xC0); }
                            else if (mask <= 127u) { db_u8(code, 0x48); db_u8(code, 0x83); db_u8(code, 0xE0); db_u8(code, (uint8_t)mask); }
                            else { db_u8(code, 0x48); db_u8(code, 0x25); db_u32(code, mask); } /* and rax, imm32 */
                        }
                        em_narrow_rax(code, ins->type);
                        em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                        rax_hot = offs[ins->dst]; rax_ty = ins->type;
                        break;
                    }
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
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    break;
                }
                case IR_SHL: case IR_SHR:
                    if (slot_const_ok && ins->b >= 0 && slot_const_ok[ins->b] && slot_const_v[ins->b] < 64u) {
                        if (p_rax != offs[ins->a] || p_rax_ty != fn->slots[ins->a].type) {
                            em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                        }
                        db_u8(code, 0x48); db_u8(code, 0xC1);
                        if (ins->op == IR_SHL)                      db_u8(code, 0xE0);
                        else if (ins->type && ins->type->is_signed) db_u8(code, 0xF8);
                        else                                        db_u8(code, 0xE8);
                        db_u8(code, (uint8_t)slot_const_v[ins->b]);
                    } else {
                        em_load_rcx_rbp(code, fn->slots[ins->b].type, offs[ins->b]);
                        em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                        db_u8(code, 0x48); db_u8(code, 0xD3);
                        if (ins->op == IR_SHL)                      db_u8(code, 0xE0);
                        else if (ins->type && ins->type->is_signed) db_u8(code, 0xF8);
                        else                                        db_u8(code, 0xE8);
                    }
                    em_narrow_rax(code, ins->type);
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = ins->type;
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
                    if (dxra_find(offs[ins->a]) >= 0 || dxra_find(offs[ins->dst]) >= 0) {
                        em_load_xmm0_rbp(code, ins->type, offs[ins->a]);
                        db_bytes(code, "\x66\x48\x0F\x7E\xC0", 5); /* movq rax, xmm0 */
                        em_mov_rcx_imm64(code, (ins->type && ins->type->kind == TY_F32) ? 0x80000000ULL : 0x8000000000000000ULL);
                        db_u8(code, 0x48); db_u8(code, 0x31); db_u8(code, 0xC8); /* xor rax, rcx */
                        db_bytes(code, "\x66\x48\x0F\x6E\xC0", 5); /* movq xmm0, rax */
                        em_store_xmm0_rbp(code, ins->type, offs[ins->dst]);
                        break;
                    }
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
                    if (p_xmm0 != offs[ins->a] || p_xmm0_ty != ins->type) {
                        em_load_xmm0_rbp(code, ins->type, offs[ins->a]);
                    }
                    em_load_xmm1_rbp(code, ins->type, offs[ins->b]);
                    uint8_t opb = (ins->op == IR_FADD) ? 0x58u : (ins->op == IR_FSUB) ? 0x5Cu : (ins->op == IR_FMUL) ? 0x59u : 0x5Eu;
                    db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x0F); db_u8(code, opb); db_u8(code, 0xC1);
                    em_store_xmm0_rbp(code, ins->type, offs[ins->dst]);
                    xmm0_hot = offs[ins->dst]; xmm0_ty = ins->type;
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
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    break;
                }
                case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
                case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                    bool cmp_imm = false;
                    int8_t ra_cmp = (ins->src_type && ins->src_type->size == 8u && !type_is_float(ins->src_type)) ? dra_find(offs[ins->a]) : -1;
                    if (slot_const_ok && ins->b >= 0 && slot_const_ok[ins->b]) {
                        uint64_t cv = slot_const_v[ins->b];
                        if ((uint64_t)(int64_t)(int32_t)cv == cv) {
                            int32_t iv = (int32_t)cv;
                            if (ra_cmp >= 0 && ra_cmp < 8 && p_rax != offs[ins->a]) {
                                uint8_t pr = X64_RA_ENC[ra_cmp];
                                uint8_t rex = (uint8_t)(0x48u | ((pr >> 3) ? 1u : 0u));
                                if (iv == 0) {
                                    db_u8(code, (uint8_t)(0x48u | ((pr >> 3) ? 5u : 0u)));
                                    db_u8(code, 0x85); db_u8(code, (uint8_t)(0xC0u | ((pr & 7u) << 3) | (pr & 7u)));
                                } else if (iv >= -128 && iv <= 127) {
                                    db_u8(code, rex); db_u8(code, 0x83); db_u8(code, (uint8_t)(0xF8u | (pr & 7u))); db_u8(code, (uint8_t)(int8_t)iv);
                                } else {
                                    db_u8(code, rex); db_u8(code, 0x81); db_u8(code, (uint8_t)(0xF8u | (pr & 7u))); db_u32(code, (uint32_t)iv);
                                }
                                cmp_imm = true;
                            } else {
                                if (p_rax != offs[ins->a] || p_rax_ty != ins->src_type) {
                                    em_load_rax_rbp(code, ins->src_type, offs[ins->a]);
                                }
                                if (iv == 0) {
                                    db_u8(code, 0x48); db_u8(code, 0x85); db_u8(code, 0xC0); /* test rax, rax */
                                } else if (iv >= -128 && iv <= 127) {
                                    db_u8(code, 0x48); db_u8(code, 0x83); db_u8(code, 0xF8); db_u8(code, (uint8_t)(int8_t)iv);
                                } else {
                                    db_u8(code, 0x48); db_u8(code, 0x3D); db_u32(code, (uint32_t)iv);
                                }
                                cmp_imm = true;
                            }
                        }
                    }
                    if (!cmp_imm) {
                        em_load_rcx_rbp(code, ins->src_type, offs[ins->b]);
                        em_load_rax_rbp(code, ins->src_type, offs[ins->a]);
                        db_u8(code, 0x48); db_u8(code, 0x39); db_u8(code, 0xC8); /* cmp rax, rcx */
                    }
                    bool s = ins->src_type && ins->src_type->is_signed;
                    uint8_t cc = 0x94;
                    if (ins->op == IR_CMP_NE)      cc = 0x95;
                    else if (ins->op == IR_CMP_LT) cc = s ? 0x9C : 0x92;
                    else if (ins->op == IR_CMP_LE) cc = s ? 0x9E : 0x96;
                    else if (ins->op == IR_CMP_GT) cc = s ? 0x9F : 0x97;
                    else if (ins->op == IR_CMP_GE) cc = s ? 0x9D : 0x93;
                    /* Fuse CMP + immediately following JMP_IF/JMP_UNLESS when condition slot has a single use. */
                    if (slot_uses && slot_addr && ins->dst >= 0 && (uint32_t)ins->dst < fn->slot_count &&
                        slot_uses[ins->dst] == 1u && !slot_addr[ins->dst] &&
                        i + 1u < fn->instr_count &&
                        (fn->instrs[i + 1u].op == IR_JMP_IF || fn->instrs[i + 1u].op == IR_JMP_UNLESS) &&
                        fn->instrs[i + 1u].a == ins->dst) {
                        const IrInstr *br = &fn->instrs[i + 1u];
                        uint8_t jcc = (uint8_t)((cc - 0x10u) ^ (br->op == IR_JMP_UNLESS ? 1u : 0u));
                        db_u8(code, 0x0F); db_u8(code, jcc);
                        fix_push(fixes, FIX_JMP_LABEL, code->len, code->len + 4u, fi, br->label_id);
                        db_u32(code, 0);
                        i++;
                        break;
                    }
                    db_u8(code, 0x0F); db_u8(code, cc); db_u8(code, 0xC0); /* setCC al */
                    db_u8(code, 0x0F); db_u8(code, 0xB6); db_u8(code, 0xC0); /* movzx eax, al */
                    em_store_rax_rbp_raw(code, ins->type, offs[ins->dst]);
                    rax_hot = offs[ins->dst]; rax_ty = ins->type;
                    break;
                }
                case IR_CALL:
                case IR_EXTERN_CALL: {
                    bool call_sret = type_needs_indirect_abi(ins->type);
                    uint32_t gpr = call_sret ? 1u : 0u;
                    uint32_t xmm = 0u;
                    uint32_t stk_cnt = 0u;
                    uint32_t reg_max = is_win ? 4u : 6u;
                    uint32_t xmm_max = is_win ? 4u : 8u;
                    /* Populate stack-passed arguments first. */
                    for (uint32_t a = 0; a < ins->arg_count; a++) {
                        const IrSlot *arg = &fn->slots[ins->args[a]];
                        bool is_ind = type_needs_indirect_abi(arg->type);
                        bool is_fp = !is_ind && type_is_float(arg->type);
                        bool on_stack = false;
                        uint32_t stk_slot = 0u;
                        if (is_win) {
                            uint32_t slot_i = (call_sret ? 1u : 0u) + a;
                            if (slot_i >= reg_max) { on_stack = true; stk_slot = slot_i * 8u; }
                        } else if (is_fp) {
                            if (xmm >= xmm_max) { on_stack = true; stk_slot = (stk_cnt++) * 8u; }
                            else xmm++;
                        } else {
                            if (gpr >= reg_max) { on_stack = true; stk_slot = (stk_cnt++) * 8u; }
                            else gpr++;
                        }
                        if (on_stack) {
                            if (is_ind) em_lea_rax_rbp(code, offs[arg->id]);
                            else em_load_rax_rbp(code, arg->type, offs[arg->id]);
                            db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0x84); db_u8(code, 0x24);
                            db_u32(code, stk_slot);
                        }
                    }
                    /* Load register args from stack slots cleanly with separate SysV counters. */
                    gpr = call_sret ? 1u : 0u;
                    xmm = 0u;
                    if (call_sret && ins->dst >= 0) {
                        em_lea_rax_rbp(code, offs[ins->dst]);
                        if (is_win) { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC1); }
                        else        { db_u8(code, 0x48); db_u8(code, 0x89); db_u8(code, 0xC7); }
                    }
                    for (uint32_t a = 0; a < ins->arg_count; a++) {
                        const IrSlot *arg = &fn->slots[ins->args[a]];
                        bool is_ind = type_needs_indirect_abi(arg->type);
                        bool is_fp = !is_ind && type_is_float(arg->type);
                        if (is_fp) {
                            uint32_t xi = is_win ? ((call_sret ? 1u : 0u) + a) : (xmm++);
                            if (xi < xmm_max) {
                                bool f32 = (arg->type->kind == TY_F32);
                                db_u8(code, f32 ? 0xF3 : 0xF2); db_u8(code, 0x0F); db_u8(code, 0x10);
                                db_u8(code, (uint8_t)(0x85u | (xi << 3)));
                                db_u32(code, (uint32_t)(-(int32_t)offs[arg->id]));
                            }
                            continue;
                        }
                        uint32_t gi = is_win ? ((call_sret ? 1u : 0u) + a) : (gpr++);
                        if (gi >= reg_max) continue;
                        if (is_ind) em_lea_rax_rbp(code, offs[arg->id]);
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
                case IR_LOAD_GLOBAL:
                    db_bytes(code, "\x48\x8D\x0D", 3); /* lea rcx, [rip + global] */
                    fix_push(fixes, FIX_LEA_GLOBAL, code->len, code->len + 4u, fi, ins->sym_index);
                    db_u32(code, 0);
                    em_load_rax_from_rcx(code, ins->type);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_STORE_GLOBAL:
                    db_bytes(code, "\x48\x8D\x0D", 3); /* lea rcx, [rip + global] */
                    fix_push(fixes, FIX_LEA_GLOBAL, code->len, code->len + 4u, fi, ins->sym_index);
                    db_u32(code, 0);
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    em_store_rax_to_rcx(code, ins->src_type);
                    break;
                case IR_ADDR_GLOBAL:
                    db_bytes(code, "\x48\x8D\x05", 3); /* lea rax, [rip + global] */
                    fix_push(fixes, FIX_LEA_GLOBAL, code->len, code->len + 4u, fi, ins->sym_index);
                    db_u32(code, 0);
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    break;
                case IR_ADDR_FN:
                    db_bytes(code, "\x48\x8D\x05", 3); /* lea rax, [rip + fn] */
                    fix_push(fixes, FIX_LEA_FN, code->len, code->len + 4u, fi, ins->sym_index);
                    db_u32(code, 0);
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    break;
                case IR_FMT_BEGIN:
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_FMT_BEGIN, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    em_store_rax_rbp(code, NULL, offs[ins->dst]);
                    em_mov_rax_imm64(code, 0);
                    em_store_rax_rbp(code, NULL, offs[ins->dst] - 8u);
                    break;
                case IR_FMT_APPEND_STR:
                    em_load_rcx_rbp(code, NULL, offs[ins->a]);
                    db_bytes(code, "\x48\x8B\x95", 3); db_u32(code, (uint32_t)(-(int32_t)(offs[ins->a] - 8u))); /* mov rdx, [rbp-len] */
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_FMT_STR, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    db_bytes(code, "\x48\x01\x85", 3); db_u32(code, (uint32_t)(-(int32_t)(offs[ins->dst] - 8u))); /* add [rbp-len], rax */
                    break;
                case IR_FMT_APPEND_INT: {
                    em_load_rcx_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    uint32_t mode = 0;
                    if (ins->src_type && ins->src_type->kind == TY_BOOL) mode = 2;
                    else if (ins->src_type && ins->src_type->is_signed)  mode = 1;
                    db_u8(code, 0xBA); db_u32(code, mode); /* mov edx, mode */
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_FMT_INT, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    db_bytes(code, "\x48\x01\x85", 3); db_u32(code, (uint32_t)(-(int32_t)(offs[ins->dst] - 8u)));
                    break;
                }
                case IR_FMT_FINISH:
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_FMT_FINISH, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    break;
                case IR_UI_SET_TEXT:
                    db_u8(code, 0xB9); db_u32(code, (uint32_t)ins->imm_u64); /* mov ecx, widget_id */
                    db_bytes(code, "\x48\x8B\x95", 3); db_u32(code, (uint32_t)(-(int32_t)offs[ins->a])); /* mov rdx, ptr */
                    db_bytes(code, "\x4C\x8B\x85", 3); db_u32(code, (uint32_t)(-(int32_t)(offs[ins->a] - 8u))); /* mov r8, len */
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_UI_SET_TEXT, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    break;
                case IR_UI_GET_TEXT:
                    db_u8(code, 0xB9); db_u32(code, (uint32_t)ins->imm_u64); /* mov ecx, widget_id */
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_UI_GET_TEXT, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0); /* returns rax=ptr, rdx=len */
                    db_bytes(code, "\x48\x89\x85", 3); db_u32(code, (uint32_t)(-(int32_t)offs[ins->dst]));
                    db_bytes(code, "\x48\x89\x95", 3); db_u32(code, (uint32_t)(-(int32_t)(offs[ins->dst] - 8u)));
                    break;
                case IR_UI_SET_VALUE:
                    em_load_rax_rbp(code, fn->slots[ins->a].type, offs[ins->a]);
                    db_bytes(code, "\x48\x89\xC2", 3); /* mov rdx, rax */
                    db_u8(code, 0xB9); db_u32(code, (uint32_t)ins->imm_u64); /* mov ecx, widget_id */
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_UI_SET_VALUE, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    break;
                case IR_UI_GET_VALUE:
                    db_u8(code, 0xB9); db_u32(code, (uint32_t)ins->imm_u64); /* mov ecx, widget_id */
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_UI_GET_VALUE, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    em_store_rax_rbp(code, ins->type, offs[ins->dst]);
                    break;
                case IR_UI_MARK_DIRTY:
                    db_u8(code, 0xB9); db_u32(code, (uint32_t)ins->imm_u64);
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_UI_MARK_DIRTY, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    break;
                case IR_ASM:
                    if (!emit_asm_block(code, ins->raw_asm, diags)) {
                        free(slot_const_ok); free(slot_const_v); free(slot_uses); free(slot_nonimm_uses); free(slot_addr);
                        free(ret_jmps);
                        free(offs);
                        regalloc_destroy(&ra);
                        regalloc_destroy(&xra);
                        g_dra.active = false;
                        dxra_clear();
                        return false;
                    }
                    break;
                default: break;
            }
        }
        free(slot_const_ok); free(slot_const_v); free(slot_uses); free(slot_nonimm_uses); free(slot_addr);

        size_t epi_off = code->len;
        for (size_t k = 0; k < ret_jmp_cnt; k++) {
            patch_i32(code, ret_jmps[k], (int32_t)((int64_t)epi_off - (int64_t)(ret_jmps[k] + 4u)));
        }
        free(ret_jmps);
        if (is_win) {
            for (uint32_t r = CZ_REGALLOC_X64_XMM_REGS; r > 0; r--) {
                uint32_t idx = r - 1u;
                if (!xra.used_reg[idx]) continue;
                db_u8(code, 0xF2); db_u8(code, 0x44); db_u8(code, 0x0F); db_u8(code, 0x10);
                db_u8(code, (uint8_t)(0x85u | (idx << 3)));
                db_u32(code, (uint32_t)(-(int32_t)xra_save_off[idx]));
            }
        }
        for (uint32_t r = CZ_REGALLOC_X64_REGS; r > 0; r--) {
            uint32_t idx = r - 1u;
            if (!ra.used_reg[idx]) continue;
            uint8_t pr = X64_RA_ENC[idx];
            db_u8(code, (uint8_t)(0x48u | ((pr >> 3) ? 4u : 0u)));
            db_u8(code, 0x8Bu);
            db_u8(code, (uint8_t)(0x85u | ((pr & 7u) << 3)));
            db_u32(code, (uint32_t)(-(int32_t)ra_save_off[idx]));
        }
        db_u8(code, 0x48); db_u8(code, 0x81); db_u8(code, 0xC4); db_u32(code, (uint32_t)frame_sz);
        db_u8(code, 0x5D); /* pop rbp */
        db_u8(code, 0xC3); /* ret */
        free(offs);
        regalloc_destroy(&ra);
        regalloc_destroy(&xra);
        g_dra.active = false;
        dxra_clear();
    }
    return true;
}


uint32_t rgb_to_cref(uint32_t rgb) {
    return ((rgb & 0xFFu) << 16) | (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu);
}

static void ui_push_leaf(DirectUiLayout *ul, const DirectUiLeaf *leaf) {
    if (ul->count == ul->cap) {
        uint32_t nc = ul->cap ? ul->cap * 2u : 16u;
        DirectUiLeaf *g = (DirectUiLeaf *)realloc(ul->leaves, (size_t)nc * sizeof(DirectUiLeaf));
        if (!g) return;
        ul->leaves = g; ul->cap = nc;
    }
    ul->leaves[ul->count++] = *leaf;
}

static int32_t find_ui_event_fn(const IrModule *mod, int32_t wid) {
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == wid) return (int32_t)fi;
    }
    return -1;
}

static int32_t ui_layout_node(
    const IrModule *mod,
    DirectUiLayout *ul,
    const CziNode *n,
    int32_t x,
    int32_t y,
    int32_t avail_w
) {
    const CziProp *p;
    int32_t pad = 0, gap = 8, fsize = 14;
    if ((p = czi_find_prop(n->props, n->prop_count, "padding")) && p->kind == CZI_VAL_INT) pad = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "gap")) && p->kind == CZI_VAL_INT) gap = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "size")) && p->kind == CZI_VAL_INT) fsize = (int32_t)p->int_val;

    if (str_eq_cstr(n->kind, "column")) {
        int32_t cy = y + pad;
        int32_t inner_w = avail_w - pad * 2;
        if (inner_w < 40) inner_w = 40;
        for (size_t i = 0; i < n->child_count; i++) {
            cy += ui_layout_node(mod, ul, n->children[i], x + pad, cy, inner_w);
            if (i + 1u < n->child_count) cy += gap;
        }
        return (cy - y) + pad;
    }
    if (str_eq_cstr(n->kind, "row")) {
        int32_t nch = (int32_t)n->child_count;
        if (nch == 0) return 0;
        int32_t inner_w = avail_w - pad * 2 - gap * (nch - 1);
        int32_t cw = inner_w / nch;
        if (cw < 40) cw = 40;
        int32_t cx = x + pad;
        int32_t max_h = 0;
        for (size_t i = 0; i < n->child_count; i++) {
            int32_t ch = ui_layout_node(mod, ul, n->children[i], cx, y + pad, cw);
            if (ch > max_h) max_h = ch;
            cx += cw + gap;
        }
        return max_h + pad * 2;
    }

    DirectUiLeaf lf;
    memset(&lf, 0, sizeof(lf));
    if (str_eq_cstr(n->kind, "button"))        lf.kind = 4;
    else if (str_eq_cstr(n->kind, "input"))    lf.kind = 5;
    else if (str_eq_cstr(n->kind, "checkbox")) lf.kind = 6;
    else if (str_eq_cstr(n->kind, "progress")) lf.kind = 7;
    else if (str_eq_cstr(n->kind, "slider"))   lf.kind = 8;
    else if (str_eq_cstr(n->kind, "textarea")) lf.kind = 9;
    else if (str_eq_cstr(n->kind, "tab"))      lf.kind = 10;
    else if (str_eq_cstr(n->kind, "list"))     lf.kind = 11;
    else if (str_eq_cstr(n->kind, "table"))    lf.kind = 12;
    else                                       lf.kind = 3;

    lf.widget_id = n->widget_id;
    lf.x = x; lf.y = y; lf.w = avail_w;
    lf.h = (lf.kind == 3) ? (fsize + 10) : (lf.kind == 4 || lf.kind == 5) ? 32 : (lf.kind == 7) ? 22 : (lf.kind == 8 || lf.kind == 10) ? 28 : (lf.kind == 9) ? 68 : (lf.kind == 11) ? 64 : (lf.kind == 12) ? 108 : 24;
    if (lf.h < 22) lf.h = 22;
    lf.rgb = ul->dark ? 0xF8FAFCu : 0x0F172Au;
    lf.colorref = rgb_to_cref(lf.rgb);
    if ((p = czi_find_prop(n->props, n->prop_count, "color")) && p->kind == CZI_VAL_COLOR) {
        lf.rgb = p->color_rgba & 0xFFFFFFu;
        lf.colorref = rgb_to_cref(lf.rgb);
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "checked")) && p->kind == CZI_VAL_BOOL && p->bool_val) {
        lf.flags = 1;
    } else if ((lf.kind == 7 || lf.kind == 8 || lf.kind == 10 || lf.kind == 11 || lf.kind == 12) && (p = czi_find_prop(n->props, n->prop_count, "value")) && p->kind == CZI_VAL_INT) {
        int32_t v = (int32_t)p->int_val;
        lf.flags = (lf.kind == 7 || lf.kind == 8) ? (v < 0 ? 0 : (v > 100 ? 100 : v)) : (v < 0 ? 0 : v);
    } else if (lf.kind == 7 || lf.kind == 8) {
        lf.flags = 50;
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "text")) && p->kind == CZI_VAL_STRING) {
        size_t tl = p->str_val.len < (CZ_UI_TEXT_CAP - 1u) ? p->str_val.len : (CZ_UI_TEXT_CAP - 1u);
        memcpy(lf.text, p->str_val.data, tl);
        lf.text[tl] = '\0';
    }
    if (lf.widget_id >= 0) lf.event_fn_idx = find_ui_event_fn(mod, lf.widget_id);
    else                   lf.event_fn_idx = -1;
    ui_push_leaf(ul, &lf);
    return lf.h;
}

bool build_direct_ui_layout(const IrModule *mod, DirectUiLayout *ul) {
    memset(ul, 0, sizeof(*ul));
    ul->width = 400; ul->height = 260; ul->dark = 1; ul->load_fn_idx = -1; ul->timer_fn_idx = -1; ul->tick_ms = 250;
    if (!mod->ui_doc) return false;
    const CziDecl *win = NULL;
    for (size_t i = 0; i < mod->ui_doc->decl_count; i++) {
        if (!mod->ui_doc->decls[i]->is_component) { win = mod->ui_doc->decls[i]; break; }
    }
    if (!win) return false;
    const CziProp *p;
    StrView title = ((p = czi_find_prop(win->props, win->prop_count, "title")) && p->kind == CZI_VAL_STRING)
        ? p->str_val : win->name;
    size_t tl = title.len < sizeof(ul->title) - 1u ? title.len : sizeof(ul->title) - 1u;
    memcpy(ul->title, title.data, tl); ul->title[tl] = '\0';
    if ((p = czi_find_prop(win->props, win->prop_count, "width")) && p->kind == CZI_VAL_INT) ul->width = (int32_t)p->int_val;
    if ((p = czi_find_prop(win->props, win->prop_count, "height")) && p->kind == CZI_VAL_INT) ul->height = (int32_t)p->int_val;
    if ((p = czi_find_prop(win->props, win->prop_count, "theme")) && str_eq_cstr(p->str_val, "light")) ul->dark = 0;
    if ((p = czi_find_prop(win->props, win->prop_count, "tick")) && p->kind == CZI_VAL_INT && p->int_val >= 16) ul->tick_ms = (int32_t)p->int_val;
    {
        unsigned int wf = CZ_WF_DEFAULT;
        if ((p = czi_find_prop(win->props, win->prop_count, "style")) && (p->kind == CZI_VAL_STRING || p->kind == CZI_VAL_IDENT)) {
            wf = cz_win_flags_from_style(cz_win_style_from_str(p->str_val.data, p->str_val.len));
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "resize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_RESIZE; else wf &= ~CZ_WF_RESIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "minimize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_MINIMIZE; else wf &= ~CZ_WF_MINIMIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "maximize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_MAXIMIZE; else wf &= ~CZ_WF_MAXIMIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "close")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_CLOSE; else wf &= ~CZ_WF_CLOSE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "topmost")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_TOPMOST; else wf &= ~CZ_WF_TOPMOST;
        }
        ul->win_flags = wf;
    }
    ul->load_fn_idx = find_ui_event_fn(mod, -1);
    ul->timer_fn_idx = find_ui_event_fn(mod, -2);

    int32_t cy = 0;
    int32_t client_w = ul->width - 16;
    if (client_w < 120) client_w = 120;
    for (size_t c = 0; c < win->child_count; c++) {
        cy += ui_layout_node(mod, ul, win->children[c], 0, cy, client_w);
    }
    return true;
}

