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
static size_t db_jmp_rel32(DirectBin *c) {
    db_u8(c, 0xE9);
    size_t off = c->len;
    db_u32(c, 0);
    return off;
}
static size_t db_jcc_rel32(DirectBin *c, uint8_t cc) {
    db_u8(c, 0x0F); db_u8(c, cc);
    size_t off = c->len;
    db_u32(c, 0);
    return off;
}
static void db_patch_here(DirectBin *c, size_t fix_off) {
    patch_i32(c, fix_off, (int32_t)((int64_t)c->len - (int64_t)(fix_off + 4u)));
}
static void db_jmp_to(DirectBin *c, size_t target_off) {
    db_u8(c, 0xE9);
    db_u32(c, (uint32_t)(int32_t)((int64_t)target_off - (int64_t)(c->len + 4u)));
}
static void db_call_to(DirectBin *c, size_t target_off) {
    db_u8(c, 0xE8);
    db_u32(c, (uint32_t)(int32_t)((int64_t)target_off - (int64_t)(c->len + 4u)));
}
typedef struct FixList FixList;
static void db_call_iat_fix(DirectBin *c, FixList *fixes, uint32_t iat_id);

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
    FIX_LEA_GLOBAL,
    FIX_LEA_FMT_BUF,
    FIX_LEA_FMT_POS,
    FIX_LEA_RT_TRUE,
    FIX_LEA_RT_FALSE,
    FIX_CALL_FMT_BEGIN,
    FIX_CALL_FMT_STR,
    FIX_CALL_FMT_INT,
    FIX_CALL_FMT_FINISH,
    FIX_CALL_UI_SET_TEXT,
    FIX_CALL_UI_MARK_DIRTY,
    FIX_CALL_UI_RUN,
    FIX_CALL_SYS_IAT,
    FIX_LEA_UI_NODES,
    FIX_LEA_UI_TEXTS,
    FIX_LEA_UI_HWND,
    FIX_LEA_UI_FOCUS,
    FIX_LEA_UI_CLS,
    FIX_LEA_UI_TITLE,
    FIX_LEA_UI_WNDPROC,
    FIX_LEA_LX_STATE,
    FIX_LEA_LX_SETUP,
    FIX_LEA_LX_SOCK,
    FIX_LEA_LX_XAUTH,
    FIX_CALL_LX_PAINT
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
static void db_call_iat_fix(DirectBin *c, FixList *fixes, uint32_t iat_id) {
    db_u8(c, 0xFF); db_u8(c, 0x15);
    fix_push(fixes, FIX_CALL_SYS_IAT, c->len, c->len + 4u, 0, iat_id);
    db_u32(c, 0);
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

typedef struct FmtStubOffs {
    size_t begin_off;
    size_t str_off;
    size_t int_off;
    size_t fin_off;
} FmtStubOffs;

static void emit_fmt_stubs(DirectBin *c, FixList *fixes, FmtStubOffs *out) {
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

static bool emit_direct_code(
    const IrModule *mod,
    bool is_win,
    DirectBin *code,
    FixList *fixes,
    size_t *fn_offs,
    size_t **label_offs_out,
    DiagList *diags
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

        /* Save incoming params with strict ABI parity (Win64 positional; SysV separate GPR & XMM counters). */
        uint32_t p_gpr = 0;
        uint32_t p_xmm = 0;
        uint32_t p_stk = 0;
        if (has_sret) {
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
            if (is_win) {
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
                case IR_UI_MARK_DIRTY:
                    db_u8(code, 0xB9); db_u32(code, (uint32_t)ins->imm_u64);
                    db_u8(code, 0xE8);
                    fix_push(fixes, FIX_CALL_UI_MARK_DIRTY, code->len, code->len + 4u, fi, 0);
                    db_u32(code, 0);
                    break;
                case IR_ASM:
                    if (!emit_asm_block(code, ins->raw_asm, diags)) {
                        free(ret_jmps);
                        free(offs);
                        return false;
                    }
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

enum SysIatId {
    SIAT_EXIT_PROCESS = 0,
    SIAT_GET_MODULE_HANDLE_A,
    SIAT_LOAD_CURSOR_A,
    SIAT_REGISTER_CLASS_EX_A,
    SIAT_CREATE_WINDOW_EX_A,
    SIAT_SHOW_WINDOW,
    SIAT_UPDATE_WINDOW,
    SIAT_GET_MESSAGE_A,
    SIAT_TRANSLATE_MESSAGE,
    SIAT_DISPATCH_MESSAGE_A,
    SIAT_DEF_WINDOW_PROC_A,
    SIAT_POST_QUIT_MESSAGE,
    SIAT_BEGIN_PAINT,
    SIAT_END_PAINT,
    SIAT_FILL_RECT,
    SIAT_DRAW_TEXT_A,
    SIAT_GET_CLIENT_RECT,
    SIAT_INVALIDATE_RECT,
    SIAT_CREATE_SOLID_BRUSH,
    SIAT_DELETE_OBJECT,
    SIAT_SET_BK_MODE,
    SIAT_SET_TEXT_COLOR,
    SIAT_COUNT
};

static const char *const SIAT_DLL[SIAT_COUNT] = {
    "kernel32.dll", "kernel32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll",
    "gdi32.dll", "gdi32.dll", "gdi32.dll", "gdi32.dll"
};

static const char *const SIAT_SYM[SIAT_COUNT] = {
    "ExitProcess", "GetModuleHandleA",
    "LoadCursorA", "RegisterClassExA", "CreateWindowExA", "ShowWindow", "UpdateWindow",
    "GetMessageA", "TranslateMessage", "DispatchMessageA", "DefWindowProcA", "PostQuitMessage",
    "BeginPaint", "EndPaint", "FillRect", "DrawTextA", "GetClientRect",
    "InvalidateRect",
    "CreateSolidBrush", "DeleteObject", "SetBkMode", "SetTextColor"
};

static uint32_t sys_iat_tag(uint32_t id) { return UINT32_MAX - 1u - id; }

static void add_dll_sym(DllGroup *groups, uint32_t *group_count, const char *dll, uint32_t tag) {
    uint32_t gi = UINT32_MAX;
    for (uint32_t g = 0; g < *group_count; g++) {
        if (strcmp(groups[g].name, dll) == 0) { gi = g; break; }
    }
    if (gi == UINT32_MAX && *group_count < 16u) {
        gi = (*group_count)++;
        snprintf(groups[gi].name, sizeof(groups[gi].name), "%s", dll);
    }
    if (gi != UINT32_MAX && groups[gi].count < 64u) {
        groups[gi].ext_indices[groups[gi].count++] = tag;
    }
}

typedef struct DirectUiLeaf {
    int32_t kind;
    int32_t widget_id;
    int32_t x, y, w, h;
    uint32_t colorref;
    uint32_t rgb;
    int32_t flags;
    int32_t event_fn_idx;
    char text[256];
} DirectUiLeaf;

typedef struct DirectUiLayout {
    char title[128];
    int32_t width;
    int32_t height;
    int32_t dark;
    int32_t load_fn_idx;
    DirectUiLeaf *leaves;
    uint32_t count;
    uint32_t cap;
} DirectUiLayout;

static uint32_t rgb_to_cref(uint32_t rgb) {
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
    else                                       lf.kind = 3;

    lf.widget_id = n->widget_id;
    lf.x = x; lf.y = y; lf.w = avail_w;
    lf.h = (lf.kind == 3) ? (fsize + 10) : (lf.kind == 4 || lf.kind == 5) ? 32 : 24;
    if (lf.h < 22) lf.h = 22;
    lf.rgb = ul->dark ? 0xF8FAFCu : 0x0F172Au;
    lf.colorref = rgb_to_cref(lf.rgb);
    if ((p = czi_find_prop(n->props, n->prop_count, "color")) && p->kind == CZI_VAL_COLOR) {
        lf.rgb = p->color_rgba & 0xFFFFFFu;
        lf.colorref = rgb_to_cref(lf.rgb);
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "checked")) && p->kind == CZI_VAL_BOOL && p->bool_val) {
        lf.flags = 1;
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "text")) && p->kind == CZI_VAL_STRING) {
        size_t tl = p->str_val.len < 255u ? p->str_val.len : 255u;
        memcpy(lf.text, p->str_val.data, tl);
        lf.text[tl] = '\0';
    }
    if (lf.widget_id >= 0) lf.event_fn_idx = find_ui_event_fn(mod, lf.widget_id);
    else                   lf.event_fn_idx = -1;
    ui_push_leaf(ul, &lf);
    return lf.h;
}

static bool build_direct_ui_layout(const IrModule *mod, DirectUiLayout *ul) {
    memset(ul, 0, sizeof(*ul));
    ul->width = 400; ul->height = 260; ul->dark = 1; ul->load_fn_idx = -1;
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
    ul->load_fn_idx = find_ui_event_fn(mod, -1);

    int32_t cy = 0;
    int32_t client_w = ul->width - 16;
    if (client_w < 120) client_w = 120;
    for (size_t c = 0; c < win->child_count; c++) {
        cy += ui_layout_node(mod, ul, win->children[c], 0, cy, client_w);
    }
    return true;
}

typedef struct UiStubOffs {
    size_t set_text_off;
    size_t mark_dirty_off;
    size_t wndproc_off;
    size_t run_off;
} UiStubOffs;

static void emit_direct_ui_stubs(DirectBin *c, FixList *fixes, const DirectUiLayout *ul, UiStubOffs *out) {
    uint32_t bg_col = ul->dark ? rgb_to_cref(0x0F172Au) : rgb_to_cref(0xF1F5F9u);
    uint32_t btn_col = ul->dark ? rgb_to_cref(0x334155u) : rgb_to_cref(0xCBD5E1u);
    uint32_t inp_col = ul->dark ? rgb_to_cref(0x1E293Bu) : rgb_to_cref(0xFFFFFFu);
    uint32_t acc_col = rgb_to_cref(0x38BDF8u);

    /* cz_ui_set_text(ecx=wid, rdx=ptr, r8=len) */
    out->set_text_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_loop = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t st_done = db_jcc_rel32(c, 0x83); /* jae done */
    db_bytes(c, "\x41\x39\x49\x04", 4);     /* cmp [r9+4], ecx */
    size_t st_found = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20", 4);     /* add r9, 32 */
    db_bytes(c, "\x49\x81\xC2\x00\x01\x00\x00", 7); /* add r10, 256 */
    db_bytes(c, "\xFF\xC0", 2);             /* inc eax */
    db_jmp_to(c, st_loop);
    db_patch_here(c, st_found);
    db_bytes(c, "\x49\x81\xF8\xFF\x00\x00\x00", 7); /* cmp r8, 255 */
    size_t st_lok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x41\xB8\xFF\x00\x00\x00", 6);
    db_patch_here(c, st_lok);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_cp = c->len;
    db_bytes(c, "\x4C\x39\xC0", 3);         /* cmp rax, r8 */
    size_t st_cp_end = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8A\x0C\x02", 3);         /* mov cl, [rdx+rax] */
    db_bytes(c, "\x41\x88\x0C\x02", 4);     /* mov [r10+rax], cl */
    db_bytes(c, "\x48\xFF\xC0", 3);
    db_jmp_to(c, st_cp);
    db_patch_here(c, st_cp_end);
    db_bytes(c, "\x41\xC6\x04\x02\x00", 5); /* mov byte [r10+rax], 0 */
    db_patch_here(c, st_done);
    db_u8(c, 0xC3);

    /* cz_ui_mark_dirty(ecx=wid) */
    out->mark_dirty_off = c->len;
    db_bytes(c, "\x48\x83\xEC\x28", 4);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x08", 3);         /* mov rcx, [rax] */
    db_bytes(c, "\x48\x85\xC9", 3);
    size_t md_skip = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x31\xD2", 2);
    db_bytes(c, "\x41\xB8\x01\x00\x00\x00", 6);
    db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
    db_patch_here(c, md_skip);
    db_bytes(c, "\x48\x83\xC4\x28\xC3", 5);

    /* cz_wnd_proc(rcx=hwnd, edx=msg, r8=wparam, r9=lparam) */
    out->wndproc_off = c->len;
    db_bytes(c, "\x81\xFA\x02\x00\x00\x00", 6); /* WM_DESTROY */
    size_t wp_not_des = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\x83\xEC\x28\x31\xC9", 6);
    db_call_iat_fix(c, fixes, SIAT_POST_QUIT_MESSAGE);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x28\xC3", 7);

    db_patch_here(c, wp_not_des);
    db_bytes(c, "\x81\xFA\x0F\x00\x00\x00", 6); /* WM_PAINT */
    size_t wp_not_pnt = db_jcc_rel32(c, 0x85);
    /* prologue: 5 pushes + sub rsp, 200 (16B aligned) */
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57", 13);
    db_bytes(c, "\x48\x81\xEC\xC8\x00\x00\x00", 7);
    db_bytes(c, "\x48\x89\xCB", 3);                         /* mov rbx, rcx (hwnd) */
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-120); /* lea rdx, [rbp-120] (ps) */
    db_call_iat_fix(c, fixes, SIAT_BEGIN_PAINT);
    db_bytes(c, "\x49\x89\xC4", 3);                         /* mov r12, rax (hdc) */
    db_bytes(c, "\x48\x89\xD9", 3);                         /* mov rcx, rbx */
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136); /* lea rdx, [rbp-136] (rc) */
    db_call_iat_fix(c, fixes, SIAT_GET_CLIENT_RECT);
    db_u8(c, 0xB9); db_u32(c, bg_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x49\x89\xC5", 3);                         /* mov r13, rax (hbr) */
    db_bytes(c, "\x4C\x89\xE1", 3);                         /* mov rcx, r12 */
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x4D\x89\xE8", 3);                         /* mov r8, r13 */
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x4C\x89\xE9", 3);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_bytes(c, "\x4C\x89\xE1\xBA\x01\x00\x00\x00", 8);     /* SetBkMode(hdc, TRANSPARENT) */
    db_call_iat_fix(c, fixes, SIAT_SET_BK_MODE);

    db_bytes(c, "\x4C\x8D\x35", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x3D", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xED", 3);                         /* xor r13d, r13d */
    size_t dr_loop = c->len;
    db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, ul->count);
    size_t dr_done = db_jcc_rel32(c, 0x83);
    /* rc = [x, y, x+w, y+h] */
    db_bytes(c, "\x41\x8B\x46\x08\x89\x85", 6); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\x8B\x4E\x0C\x89\x8D", 6); db_u32(c, (uint32_t)-132);
    db_bytes(c, "\x41\x03\x46\x10\x89\x85", 6); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x41\x03\x4E\x14\x89\x8D", 6); db_u32(c, (uint32_t)-124);
    /* Check kind == 4 (button) or kind == 5 (input) */
    db_bytes(c, "\x41\x8B\x06", 3);                         /* mov eax, [r14] */
    db_bytes(c, "\x83\xF8\x04", 3);
    size_t k_btn = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x05", 3);
    size_t k_inp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x06", 3);
    size_t k_chk = db_jcc_rel32(c, 0x84);
    size_t after_bg = db_jmp_rel32(c);
    db_patch_here(c, k_btn);
    db_u8(c, 0xB9); db_u32(c, btn_col);
    size_t do_fill = db_jmp_rel32(c);
    db_patch_here(c, k_inp);
    db_u8(c, 0xB9); db_u32(c, inp_col);
    db_patch_here(c, do_fill);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1", 3);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    size_t after_bg2 = db_jmp_rel32(c);

    /* checkbox box at [rbp-160] */
    db_patch_here(c, k_chk);
    db_bytes(c, "\x41\x8B\x46\x08\x89\x85", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x83\xC0\x0E\x89\x85", 5); db_u32(c, (uint32_t)-152);
    db_bytes(c, "\x41\x8B\x4E\x0C\x83\xC1\x04\x89\x8D", 9); db_u32(c, (uint32_t)-156);
    db_bytes(c, "\x83\xC1\x0E\x89\x8D", 5); db_u32(c, (uint32_t)-148);
    db_u8(c, 0xB9); db_u32(c, btn_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_bytes(c, "\x41\xF6\x46\x1C\x01", 5); /* test byte [r14+28], 1 */
    size_t not_chk = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\x85", 2); db_u32(c, (uint32_t)-160); db_u8(c, 3);
    db_bytes(c, "\x83\x85", 2); db_u32(c, (uint32_t)-156); db_u8(c, 3);
    db_bytes(c, "\x83\xAD", 2); db_u32(c, (uint32_t)-152); db_u8(c, 3);
    db_bytes(c, "\x83\xAD", 2); db_u32(c, (uint32_t)-148); db_u8(c, 3);
    db_u8(c, 0xB9); db_u32(c, acc_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_patch_here(c, not_chk);
    db_bytes(c, "\x83\x85", 2); db_u32(c, (uint32_t)-136); db_u8(c, 22);

    db_patch_here(c, after_bg);
    db_patch_here(c, after_bg2);
    db_bytes(c, "\x4C\x89\xE1\x41\x8B\x56\x18", 7); /* mov rcx, r12; mov edx, [r14+24] */
    db_call_iat_fix(c, fixes, SIAT_SET_TEXT_COLOR);
    db_bytes(c, "\xB8\x24\x00\x00\x00", 5);         /* DT_SINGLELINE | DT_VCENTER */
    db_bytes(c, "\x41\x83\x3E\x04", 4);             /* cmp dword [r14], 4 */
    size_t not_ctr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB8\x25\x00\x00\x00", 5);         /* | DT_CENTER */
    db_patch_here(c, not_ctr);
    db_bytes(c, "\x89\x44\x24\x20", 4);             /* [rsp+32] = flags */
    db_bytes(c, "\x4C\x89\xE1\x4C\x89\xFA\x41\xB8\xFF\xFF\xFF\xFF", 12);
    db_bytes(c, "\x4C\x8D\x8D", 3); db_u32(c, (uint32_t)-136); /* lea r9, [rbp-136] */
    db_call_iat_fix(c, fixes, SIAT_DRAW_TEXT_A);
    db_bytes(c, "\x49\x83\xC6\x20", 4);
    db_bytes(c, "\x49\x81\xC7\x00\x01\x00\x00", 7);
    db_bytes(c, "\x41\xFF\xC5", 3);
    db_jmp_to(c, dr_loop);

    db_patch_here(c, dr_done);
    db_bytes(c, "\x48\x89\xD9\x48\x8D\x95", 6); db_u32(c, (uint32_t)-120);
    db_call_iat_fix(c, fixes, SIAT_END_PAINT);
    db_bytes(c, "\x31\xC0\x48\x81\xC4\xC8\x00\x00\x00", 9);
    db_bytes(c, "\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 11);

    /* WM_LBUTTONUP */
    db_patch_here(c, wp_not_pnt);
    db_bytes(c, "\x81\xFA\x02\x02\x00\x00", 6);
    size_t wp_not_lbu = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x48\x83\xEC\x30", 15);
    db_bytes(c, "\x48\x89\xCB", 3);                 /* mov rbx, rcx (hwnd) */
    db_bytes(c, "\x45\x0F\xBF\xE1", 4);             /* movsx r12d, r9w */
    db_bytes(c, "\x45\x89\xCD\x41\xC1\xFD\x10", 7); /* mov r13d, r9d; sar r13d, 16 */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC7\x00\xFF\xFF\xFF\xFF", 6);     /* focus_idx = -1 */
    db_bytes(c, "\x4C\x8D\x35", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);

    size_t hit_done_jmps[64];
    size_t hd_cnt = 0;
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6) continue;
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)lf->x);
        size_t m1 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)(lf->x + lf->w));
        size_t m2 = db_jcc_rel32(c, 0x8D);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)lf->y);
        size_t m3 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)(lf->y + lf->h));
        size_t m4 = db_jcc_rel32(c, 0x8D);
        if (lf->kind == 5) {
            db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
            db_bytes(c, "\xC7\x00", 2); db_u32(c, i); /* focus_idx = i */
        } else if (lf->kind == 6) {
            db_bytes(c, "\x41\x83\xB6", 3); db_u32(c, i * 32u + 28u); db_u8(c, 1);
        }
        if (lf->event_fn_idx >= 0) {
            db_u8(c, 0xE8);
            fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)lf->event_fn_idx);
            db_u32(c, 0);
        }
        db_bytes(c, "\x48\x89\xD9\x31\xD2\x41\xB8\x01\x00\x00\x00", 11);
        db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
        if (hd_cnt < 64u) hit_done_jmps[hd_cnt++] = db_jmp_rel32(c);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    for (size_t k = 0; k < hd_cnt; k++) db_patch_here(c, hit_done_jmps[k]);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x30\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 15);

    /* WM_CHAR (0x0102): edit focused input widget text in-place */
    db_patch_here(c, wp_not_lbu);
    db_bytes(c, "\x81\xFA\x02\x01\x00\x00", 6);
    size_t wp_def = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\x83\xEC\x28", 4);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x8B\x10", 2);                     /* mov edx, [rax] (focus_idx) */
    db_bytes(c, "\x85\xD2", 2);
    size_t ch_done1 = db_jcc_rel32(c, 0x88);        /* js done */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC1\xE2\x08\x4C\x01\xD2", 6);     /* rdx = texts + focus*256 */
    db_bytes(c, "\x31\xC0", 2);
    size_t ch_len = c->len;
    db_bytes(c, "\x80\x3C\x02\x00", 4);             /* cmp byte [rdx+rax], 0 */
    size_t ch_gotlen = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xFF\xC0", 2);
    db_bytes(c, "\x3D\xFF\x00\x00\x00", 5);
    size_t ch_lenend = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, ch_len);
    db_patch_here(c, ch_gotlen);
    db_patch_here(c, ch_lenend);
    db_bytes(c, "\x41\x83\xF8\x08", 4);             /* Backspace? */
    size_t ch_not_bs = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x85\xC0", 2);
    size_t ch_bs_skip = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xC6\x44\x02\xFF\x00", 5);         /* [rdx+rax-1] = 0 */
    size_t ch_redraw = db_jmp_rel32(c);
    db_patch_here(c, ch_not_bs);
    db_bytes(c, "\x41\x83\xF8\x20", 4);
    size_t ch_skip2 = db_jcc_rel32(c, 0x82);        /* < 0x20 */
    db_bytes(c, "\x41\x83\xF8\x7E", 4);
    size_t ch_skip3 = db_jcc_rel32(c, 0x87);        /* > 0x7E */
    db_bytes(c, "\x3D\xFF\x00\x00\x00", 5);
    size_t ch_skip4 = db_jcc_rel32(c, 0x83);        /* >= 255 */
    db_bytes(c, "\x44\x88\x04\x02", 4);             /* [rdx+rax] = r8b */
    db_bytes(c, "\xC6\x44\x02\x01\x00", 5);         /* [rdx+rax+1] = 0 */
    db_patch_here(c, ch_redraw);
    db_bytes(c, "\x31\xD2\x41\xB8\x01\x00\x00\x00", 8);
    db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
    db_patch_here(c, ch_done1);
    db_patch_here(c, ch_bs_skip);
    db_patch_here(c, ch_skip2);
    db_patch_here(c, ch_skip3);
    db_patch_here(c, ch_skip4);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x28\xC3", 7);

    /* default -> DefWindowProcA */
    db_patch_here(c, wp_def);
    db_bytes(c, "\xFF\x25", 2);
    fix_push(fixes, FIX_CALL_SYS_IAT, c->len, c->len + 4u, 0, SIAT_DEF_WINDOW_PROC_A);
    db_u32(c, 0);

    /* cz_ui_run() -> eax = 0 */
    out->run_off = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x48\x81\xEC\xF0\x00\x00\x00", 11); /* sub rsp, 240 */
    db_bytes(c, "\x31\xC0", 2);
    for (int z = 0; z < 10; z++) {
        db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)(-80 + z * 8));
    }
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-80); db_u32(c, 80u); /* cbSize */
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-76); db_u32(c, 3u);  /* style */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_WNDPROC, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-72);
    db_bytes(c, "\x31\xC9", 2);
    db_call_iat_fix(c, fixes, SIAT_GET_MODULE_HANDLE_A);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-56); /* wc.hInstance */
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-136); /* save hInst */
    db_bytes(c, "\x31\xC9\xBA\x00\x7F\x00\x00", 7); /* LoadCursorA(NULL, 32512) */
    db_call_iat_fix(c, fixes, SIAT_LOAD_CURSOR_A);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-40);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_CLS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-16);
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-80);
    db_call_iat_fix(c, fixes, SIAT_REGISTER_CLASS_EX_A);
    /* CreateWindowExA(0, cls, title, 0x00CF0000, CW_USEDEFAULT, CW_USEDEFAULT, w, h, 0, 0, hInst, 0) */
    db_bytes(c, "\x31\xC9", 2);
    db_bytes(c, "\x48\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_CLS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_TITLE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\xB9\x00\x00\xCF\x00", 6);
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, 0x80000000u);
    db_bytes(c, "\xC7\x44\x24\x28", 4); db_u32(c, 0x80000000u);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\xC7\x44\x24\x38", 4); db_u32(c, (uint32_t)ul->height);
    db_bytes(c, "\x48\xC7\x44\x24\x40\x00\x00\x00\x00", 9);
    db_bytes(c, "\x48\xC7\x44\x24\x48\x00\x00\x00\x00", 9);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x48\x89\x44\x24\x50", 5);
    db_bytes(c, "\x48\xC7\x44\x24\x58\x00\x00\x00\x00", 9);
    db_call_iat_fix(c, fixes, SIAT_CREATE_WINDOW_EX_A);
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x01", 3);
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC7\x01\xFF\xFF\xFF\xFF", 6); /* focus_idx = -1 initially */
    if (ul->load_fn_idx >= 0) {
        db_u8(c, 0xE8);
        fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->load_fn_idx);
        db_u32(c, 0);
    }
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x08\xBA\x05\x00\x00\x00", 8);
    db_call_iat_fix(c, fixes, SIAT_SHOW_WINDOW);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x08", 3);
    db_call_iat_fix(c, fixes, SIAT_UPDATE_WINDOW);
    size_t msg_loop = c->len;
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x31\xD2\x45\x31\xC0\x45\x31\xC9", 8);
    db_call_iat_fix(c, fixes, SIAT_GET_MESSAGE_A);
    db_bytes(c, "\x85\xC0", 2);
    size_t msg_done = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-128);
    db_call_iat_fix(c, fixes, SIAT_TRANSLATE_MESSAGE);
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-128);
    db_call_iat_fix(c, fixes, SIAT_DISPATCH_MESSAGE_A);
    db_jmp_to(c, msg_loop);
    db_patch_here(c, msg_done);
    db_bytes(c, "\x31\xC0\x48\x81\xC4\xF0\x00\x00\x00\x5D\xC3", 11);
}

bool direct_emit_pe64(const IrModule *mod, DirectBin *out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    if (!mod || (mod->main_func_index < 0 && mod->ui_doc == NULL)) return false;

    DirectBin code; memset(&code, 0, sizeof(code));
    FixList fixes; memset(&fixes, 0, sizeof(fixes));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    DirectUiLayout ui_layout;
    bool has_ui = build_direct_ui_layout(mod, &ui_layout);
    FmtStubOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    UiStubOffs ui_offs; memset(&ui_offs, 0, sizeof(ui_offs));

    /* _start at offset 0 of .text (RVA 0x1000) */
    db_u8(&code, 0x48); db_u8(&code, 0x83); db_u8(&code, 0xEC); db_u8(&code, 0x28); /* sub rsp, 40 */
    if (mod->main_func_index >= 0) {
        db_u8(&code, 0xE8);
        fix_push(&fixes, FIX_CALL_FN, code.len, code.len + 4u, 0, (uint32_t)mod->main_func_index);
        db_u32(&code, 0);
    } else {
        db_u8(&code, 0xE8);
        fix_push(&fixes, FIX_CALL_UI_RUN, code.len, code.len + 4u, 0, 0);
        db_u32(&code, 0);
    }
    db_u8(&code, 0x89); db_u8(&code, 0xC1); /* mov ecx, eax */
    db_call_iat_fix(&code, &fixes, SIAT_EXIT_PROCESS);
    db_u8(&code, 0x0F); db_u8(&code, 0x0B); /* ud2 */

    emit_fmt_stubs(&code, &fixes, &fmt_offs);
    if (has_ui) emit_direct_ui_stubs(&code, &fixes, &ui_layout, &ui_offs);

    bool ok = emit_direct_code(mod, true, &code, &fixes, fn_offs, lbl_offs, diags);
    if (!ok) goto cleanup;

    /* Group externs + synthetic Win32 imports by DLL name. */
    DllGroup groups[16];
    uint32_t group_count = 0;
    memset(groups, 0, sizeof(groups));
    uint32_t exit_ext_idx = UINT32_MAX;
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        const IrExtern *ex = &mod->externs[i];
        char dname[64];
        size_t dl = ex->lib_name.len < 63u ? ex->lib_name.len : 63u;
        memcpy(dname, ex->lib_name.data, dl); dname[dl] = '\0';
        if (dl == 0) memcpy(dname, "kernel32.dll", 13u);
        if (str_eq_cstr(ex->sym_name, "ExitProcess")) exit_ext_idx = i;
        add_dll_sym(groups, &group_count, dname, i);
    }
    if (exit_ext_idx == UINT32_MAX) {
        add_dll_sym(groups, &group_count, SIAT_DLL[SIAT_EXIT_PROCESS], sys_iat_tag(SIAT_EXIT_PROCESS));
    }
    if (has_ui) {
        for (uint32_t s = 1; s < SIAT_COUNT; s++) {
            add_dll_sym(groups, &group_count, SIAT_DLL[s], sys_iat_tag(s));
        }
    }

    size_t text_vsize = code.len;
    size_t text_rsize = align_up(text_vsize, 0x200u);
    size_t text_rva = 0x1000u;
    size_t rdata_rva = text_rva + align_up(text_vsize, 0x1000u);

    /* Build .rdata (RW): strings + globals + rt_true/false + UI tables + IDT/ILT/IAT */
    DirectBin rdata; memset(&rdata, 0, sizeof(rdata));
    size_t *str_rvas = (size_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(size_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        str_rvas[i] = rdata_rva + rdata.len;
        if (mod->strings[i].data.len > 0) db_bytes(&rdata, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&rdata, 0);
    }
    size_t rt_true_rva = rdata_rva + rdata.len;
    db_bytes(&rdata, "true", 4);
    size_t rt_false_rva = rdata_rva + rdata.len;
    db_bytes(&rdata, "false", 5);

    db_pad_to(&rdata, 8u);
    size_t *glob_rvas = (size_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(size_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_rvas[i] = rdata_rva + rdata.len;
        db_u64(&rdata, mod->globals[i].init_u64);
    }

    size_t ui_nodes_rva = 0, ui_texts_rva = 0, ui_cls_rva = 0, ui_title_rva = 0;
    if (has_ui) {
        ui_cls_rva = rdata_rva + rdata.len;
        db_bytes(&rdata, "CzDirectWin\0", 12);
        ui_title_rva = rdata_rva + rdata.len;
        db_bytes(&rdata, ui_layout.title, strlen(ui_layout.title) + 1u);
        db_pad_to(&rdata, 8u);
        ui_nodes_rva = rdata_rva + rdata.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const DirectUiLeaf *lf = &ui_layout.leaves[i];
            db_u32(&rdata, (uint32_t)lf->kind);
            db_u32(&rdata, (uint32_t)lf->widget_id);
            db_u32(&rdata, (uint32_t)lf->x);
            db_u32(&rdata, (uint32_t)lf->y);
            db_u32(&rdata, (uint32_t)lf->w);
            db_u32(&rdata, (uint32_t)lf->h);
            db_u32(&rdata, lf->colorref);
            db_u32(&rdata, (uint32_t)lf->flags);
        }
        ui_texts_rva = rdata_rva + rdata.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            db_bytes(&rdata, ui_layout.leaves[i].text, 256u);
        }
    }

    db_pad_to(&rdata, 8u);
    size_t idt_off = rdata.len;
    size_t idt_rva = rdata_rva + idt_off;
    size_t idt_sz = (size_t)(group_count + 1u) * 20u;
    db_zeros(&rdata, idt_sz);

    size_t *ext_iat_rva = (size_t *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(size_t));
    size_t sys_iat_rva[SIAT_COUNT];
    memset(sys_iat_rva, 0, sizeof(sys_iat_rva));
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
            bool is_sys = (ei >= UINT32_MAX - SIAT_COUNT);
            uint32_t sid = is_sys ? (UINT32_MAX - 1u - ei) : 0u;
            const char *sname = is_sys ? SIAT_SYM[sid] : NULL;
            size_t slen = is_sys ? strlen(sname) : mod->externs[ei].sym_name.len;
            db_pad_to(&rdata, 2u);
            size_t hn_rva = rdata_rva + rdata.len;
            db_u16(&rdata, 0);
            if (is_sys) db_bytes(&rdata, sname, slen + 1u);
            else { db_bytes(&rdata, mod->externs[ei].sym_name.data, slen); db_u8(&rdata, 0); }
            patch_u64(&rdata, ilt_off + (size_t)k * 8u, hn_rva);
            patch_u64(&rdata, iat_off + (size_t)k * 8u, hn_rva);
            if (is_sys) sys_iat_rva[sid] = iat_rva + (size_t)k * 8u;
            else        ext_iat_rva[ei] = iat_rva + (size_t)k * 8u;
        }
        size_t desc = idt_off + (size_t)g * 20u;
        patch_u32(&rdata, desc + 0, (uint32_t)ilt_rva);
        patch_u32(&rdata, desc + 12, (uint32_t)dll_name_rva);
        patch_u32(&rdata, desc + 16, (uint32_t)iat_rva);
    }
    if (exit_ext_idx != UINT32_MAX) sys_iat_rva[SIAT_EXIT_PROCESS] = ext_iat_rva[exit_ext_idx];

    size_t rdata_vsize = rdata.len;
    size_t rdata_rsize = align_up(rdata_vsize, 0x200u);
    size_t bss_rva = rdata_rva + align_up(rdata_vsize, 0x1000u);
    size_t fmt_pos_rva = bss_rva;
    size_t fmt_buf_rva = bss_rva + 8u;
    size_t ui_hwnd_rva = bss_rva + 8u + 16384u;
    size_t ui_focus_rva = ui_hwnd_rva + 8u;
    size_t bss_vsize = 8u + 16384u + 16u;

    /* Resolve all fixups in .text */
    for (size_t i = 0; i < fixes.count; i++) {
        const Fixup *fx = &fixes.items[i];
        int64_t target_rva = 0;
        switch (fx->kind) {
            case FIX_JMP_LABEL:       target_rva = (int64_t)(text_rva + lbl_offs[fx->fn_idx][fx->target_id]); break;
            case FIX_CALL_FN:         target_rva = (int64_t)(text_rva + fn_offs[fx->target_id]); break;
            case FIX_CALL_EXTERN_IAT: target_rva = (int64_t)ext_iat_rva[fx->target_id]; break;
            case FIX_CALL_SYS_IAT:    target_rva = (int64_t)sys_iat_rva[fx->target_id]; break;
            case FIX_LEA_STR:         target_rva = (int64_t)str_rvas[fx->target_id]; break;
            case FIX_LEA_GLOBAL:      target_rva = (int64_t)glob_rvas[fx->target_id]; break;
            case FIX_LEA_FMT_POS:     target_rva = (int64_t)fmt_pos_rva; break;
            case FIX_LEA_FMT_BUF:     target_rva = (int64_t)fmt_buf_rva; break;
            case FIX_LEA_RT_TRUE:     target_rva = (int64_t)rt_true_rva; break;
            case FIX_LEA_RT_FALSE:    target_rva = (int64_t)rt_false_rva; break;
            case FIX_CALL_FMT_BEGIN:  target_rva = (int64_t)(text_rva + fmt_offs.begin_off); break;
            case FIX_CALL_FMT_STR:    target_rva = (int64_t)(text_rva + fmt_offs.str_off); break;
            case FIX_CALL_FMT_INT:    target_rva = (int64_t)(text_rva + fmt_offs.int_off); break;
            case FIX_CALL_FMT_FINISH: target_rva = (int64_t)(text_rva + fmt_offs.fin_off); break;
            case FIX_CALL_UI_SET_TEXT:   target_rva = (int64_t)(text_rva + ui_offs.set_text_off); break;
            case FIX_CALL_UI_MARK_DIRTY: target_rva = (int64_t)(text_rva + ui_offs.mark_dirty_off); break;
            case FIX_CALL_UI_RUN:     target_rva = (int64_t)(text_rva + ui_offs.run_off); break;
            case FIX_LEA_UI_NODES:    target_rva = (int64_t)ui_nodes_rva; break;
            case FIX_LEA_UI_TEXTS:    target_rva = (int64_t)ui_texts_rva; break;
            case FIX_LEA_UI_HWND:     target_rva = (int64_t)ui_hwnd_rva; break;
            case FIX_LEA_UI_FOCUS:    target_rva = (int64_t)ui_focus_rva; break;
            case FIX_LEA_UI_CLS:      target_rva = (int64_t)ui_cls_rva; break;
            case FIX_LEA_UI_TITLE:    target_rva = (int64_t)ui_title_rva; break;
            case FIX_LEA_UI_WNDPROC:  target_rva = (int64_t)(text_rva + ui_offs.wndproc_off); break;
            default: continue;
        }
        patch_i32(&code, fx->patch_off, (int32_t)(target_rva - (int64_t)(text_rva + fx->next_ip)));
    }

    size_t size_of_image = bss_rva + align_up(bss_vsize, 0x1000u);
    size_t hdr_size = 0x200u;

    /* DOS header */
    db_u8(out, 'M'); db_u8(out, 'Z'); db_zeros(out, 58); db_u32(out, 0x40u);
    /* PE signature + COFF header */
    db_bytes(out, "PE\0\0", 4);
    db_u16(out, 0x8664u);          /* Machine: AMD64 */
    db_u16(out, 3u);               /* NumberOfSections (.text, .rdata, .bss) */
    db_u32(out, 0u);               /* TimeDateStamp */
    db_u32(out, 0u); db_u32(out, 0u);
    db_u16(out, 240u);             /* SizeOfOptionalHeader */
    db_u16(out, 0x0022u);
    /* OptionalHeader64 */
    db_u16(out, 0x020Bu);          /* PE32+ */
    db_u8(out, 1); db_u8(out, 0);
    db_u32(out, (uint32_t)text_rsize);
    db_u32(out, (uint32_t)rdata_rsize);
    db_u32(out, (uint32_t)align_up(bss_vsize, 0x200u));
    db_u32(out, (uint32_t)text_rva);
    db_u32(out, (uint32_t)text_rva);
    db_u64(out, 0x140000000ULL);
    db_u32(out, 0x1000u);
    db_u32(out, 0x200u);
    db_u16(out, 6); db_u16(out, 0);
    db_u16(out, 0); db_u16(out, 0);
    db_u16(out, 6); db_u16(out, 0);
    db_u32(out, 0);
    db_u32(out, (uint32_t)size_of_image);
    db_u32(out, (uint32_t)hdr_size);
    db_u32(out, 0);
    db_u16(out, has_ui ? 2u : 3u); /* 2 = WINDOWS_GUI, 3 = WINDOWS_CUI */
    db_u16(out, 0x0160u);
    db_u64(out, 0x100000ULL); db_u64(out, 0x1000ULL);
    db_u64(out, 0x100000ULL); db_u64(out, 0x1000ULL);
    db_u32(out, 0); db_u32(out, 16u);
    for (int d = 0; d < 16; d++) {
        if (d == 1)       { db_u32(out, (uint32_t)idt_rva); db_u32(out, (uint32_t)idt_sz); }
        else if (d == 12) { db_u32(out, (uint32_t)(rdata_rva + iat_start_off)); db_u32(out, (uint32_t)(iat_end_off - iat_start_off)); }
        else              { db_u32(out, 0); db_u32(out, 0); }
    }
    /* Section 1: .text */
    db_bytes(out, ".text\0\0\0", 8);
    db_u32(out, (uint32_t)text_vsize); db_u32(out, (uint32_t)text_rva);
    db_u32(out, (uint32_t)text_rsize); db_u32(out, (uint32_t)hdr_size);
    db_zeros(out, 12); db_u32(out, 0x60000020u);
    /* Section 2: .rdata (RW) */
    db_bytes(out, ".rdata\0\0", 8);
    db_u32(out, (uint32_t)rdata_vsize); db_u32(out, (uint32_t)rdata_rva);
    db_u32(out, (uint32_t)rdata_rsize); db_u32(out, (uint32_t)(hdr_size + text_rsize));
    db_zeros(out, 12); db_u32(out, 0xC0000040u);
    /* Section 3: .bss (zero bytes on disk!) */
    db_bytes(out, ".bss\0\0\0\0", 8);
    db_u32(out, (uint32_t)bss_vsize); db_u32(out, (uint32_t)bss_rva);
    db_u32(out, 0u); db_u32(out, 0u);
    db_zeros(out, 12); db_u32(out, 0xC0000080u);
    db_pad_to(out, 0x200u);
    db_bytes(out, code.data, code.len);
    db_pad_to(out, 0x200u);
    db_bytes(out, rdata.data, rdata.len);
    db_pad_to(out, 0x200u);

    free(str_rvas);
    free(glob_rvas);
    free(ext_iat_rva);
    direct_bin_destroy(&rdata);
cleanup:
    free(ui_layout.leaves);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fixes.items);
    direct_bin_destroy(&code);
    return ok;
}

/* Zero-libc Linux X11 core protocol v11 machine-code stubs for --direct ELF64 GUI (*.czi) */
static void emit_direct_lx_ui_stubs(
    DirectBin *c,
    FixList *fixes,
    const DirectUiLayout *ul,
    UiStubOffs *out,
    size_t *paint_off_out
) {
    /* g_lx_state layout (32B in RW .bss):
     *   [+0]  int64_t fd
     *   [+8]  uint32_t win_id
     *   [+12] uint32_t gc_id
     */
    uint32_t bg_rgb  = ul->dark ? 0x0F172Au : 0xF8FAFCu;
    uint32_t btn_rgb = ul->dark ? 0x1E293Bu : 0xE2E8F0u;
    uint32_t inp_rgb = ul->dark ? 0x0F172Au : 0xFFFFFFu;
    uint32_t brd_rgb = ul->dark ? 0x475569u : 0x94A3B8u;
    uint32_t acc_rgb = 0x2563EBu;

    /* Helper: lx_wr_all(rdi=buf, rsi=len) */
    size_t wr_off = c->len;
    db_bytes(c, "\x53\x41\x54\x41\x55\x49\x89\xFC\x49\x89\xF5", 11); /* push rbx,r12,r13; r12=buf, r13=len */
    db_bytes(c, "\x48\x8D\x1D", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x1B", 3); /* rbx = fd */
    size_t wr_loop = c->len;
    db_bytes(c, "\x4D\x85\xED", 3);
    size_t wr_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xE6\x4C\x89\xEA\xB8\x01\x00\x00\x00\x0F\x05", 16); /* write */
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t wr_err = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x49\x01\xC4\x49\x29\xC5", 6);
    db_jmp_to(c, wr_loop);
    db_patch_here(c, wr_ok);
    db_bytes(c, "\xB8\x01\x00\x00\x00", 5);
    size_t wr_end = db_jmp_rel32(c);
    db_patch_here(c, wr_err);
    db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, wr_end);
    db_bytes(c, "\x41\x5D\x41\x5C\x5B\xC3", 6);

    /* Helper: lx_rd_all(rdi=buf, rsi=len) */
    size_t rd_off = c->len;
    db_bytes(c, "\x53\x41\x54\x41\x55\x49\x89\xFC\x49\x89\xF5", 11);
    db_bytes(c, "\x48\x8D\x1D", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x1B", 3);
    size_t rd_loop = c->len;
    db_bytes(c, "\x4D\x85\xED", 3);
    size_t rd_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xE6\x4C\x89\xEA\x31\xC0\x0F\x05", 13); /* read */
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t rd_err = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x49\x01\xC4\x49\x29\xC5", 6);
    db_jmp_to(c, rd_loop);
    db_patch_here(c, rd_ok);
    db_bytes(c, "\xB8\x01\x00\x00\x00", 5);
    size_t rd_end = db_jmp_rel32(c);
    db_patch_here(c, rd_err);
    db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, rd_end);
    db_bytes(c, "\x41\x5D\x41\x5C\x5B\xC3", 6);

    /* Helper: lx_box_op(edi=x, esi=y, edx=w, ecx=h, r8d=rgb, r9d=opcode [70=fill, 67=rect]) */
    size_t box_off = c->len;
    db_bytes(c, "\x48\x83\xEC\x28", 4);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x8B\x5A\x08", 4); /* r11d = win_id */
    db_bytes(c, "\x45\x8B\x52\x0C", 4); /* r10d = gc_id */
    /* ChangeGC(gc, GCForeground=4, rgb) at [rsp+0..15] */
    db_bytes(c, "\xC7\x04\x24\x38\x00\x04\x00", 7);
    db_bytes(c, "\x44\x89\x54\x24\x04", 5);
    db_bytes(c, "\xC7\x44\x24\x08\x04\x00\x00\x00", 8);
    db_bytes(c, "\x44\x89\x44\x24\x0C", 5);
    /* PolyFillRectangle/PolyRectangle at [rsp+16..35] */
    db_bytes(c, "\x44\x88\x4C\x24\x10\xC6\x44\x24\x11\x00\x66\xC7\x44\x24\x12\x05\x00", 17);
    db_bytes(c, "\x44\x89\x5C\x24\x14", 5);
    db_bytes(c, "\x44\x89\x54\x24\x18", 5);
    db_bytes(c, "\x66\x89\x7C\x24\x1C\x66\x89\x74\x24\x1E", 10);
    db_bytes(c, "\x66\x89\x54\x24\x20\x66\x89\x4C\x24\x22", 10);
    db_bytes(c, "\x48\x89\xE7\xBE\x24\x00\x00\x00", 8); /* write both 16+20 = 36 bytes at once! */
    db_call_to(c, wr_off);
    db_bytes(c, "\x48\x83\xC4\x28\xC3", 5);

    /* Helper: lx_draw_text(edi=x, esi=y, rdx=cstr, ecx=fg, r8d=bg) */
    size_t txt_off = c->len;
    db_bytes(c, "\x53\x48\x81\xEC\x30\x01\x00\x00", 8); /* push rbx; sub rsp, 304 */
    /* Measure strlen(rdx) -> r9d (clamp 255) */
    db_bytes(c, "\x45\x31\xC9", 3);
    size_t sl_loop = c->len;
    db_bytes(c, "\x42\x80\x3C\x0A\x00", 5); /* cmp byte [rdx+r9], 0 */
    size_t sl_done = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\xFF\xC1", 3);
    db_bytes(c, "\x41\x81\xF9\xFF\x00\x00\x00", 7);
    size_t sl_cap = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, sl_loop);
    db_patch_here(c, sl_done);
    db_patch_here(c, sl_cap);
    db_bytes(c, "\x45\x85\xC9", 3);
    size_t tx_empty = db_jcc_rel32(c, 0x84);
    /* Emit ChangeGC(gc, 12, fg, bg) at [rsp+0..19] */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x8B\x5A\x08", 4); /* r11d = win_id */
    db_bytes(c, "\x45\x8B\x52\x0C", 4); /* r10d = gc_id */
    db_bytes(c, "\xC7\x04\x24\x38\x00\x05\x00", 7);
    db_bytes(c, "\x44\x89\x54\x24\x04", 5);
    db_bytes(c, "\xC7\x44\x24\x08\x0C\x00\x00\x00", 8);
    db_bytes(c, "\x89\x4C\x24\x0C", 4);
    db_bytes(c, "\x44\x89\x44\x24\x10", 5);
    /* ImageText8 header at [rsp+20..35]: padded total = (16 + len + 3) & ~3 */
    db_bytes(c, "\x41\x8D\x59\x13\x83\xE3\xFC", 7); /* ebx = (r9d + 19) & ~3 */
    db_bytes(c, "\xC6\x44\x24\x14\x4C", 5);         /* opcode 76 */
    db_bytes(c, "\x44\x88\x4C\x24\x15", 5);         /* len */
    db_bytes(c, "\x89\xD8\xC1\xE8\x02\x66\x89\x44\x24\x16", 10); /* dwords */
    db_bytes(c, "\x44\x89\x5C\x24\x18", 5);         /* win_id */
    db_bytes(c, "\x44\x89\x54\x24\x1C", 5);         /* gc_id */
    db_bytes(c, "\x66\x89\x7C\x24\x20\x66\x89\x74\x24\x22", 10); /* x, y */
    /* Zero padding bytes at tail + copy string bytes to [rsp+36] */
    db_bytes(c, "\x31\xC0", 2);
    size_t cp_l = c->len;
    db_bytes(c, "\x44\x39\xC8", 3);
    size_t cp_e = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x44\x8A\x14\x02", 4);             /* mov r10b, [rdx+rax] */
    db_bytes(c, "\x44\x88\x54\x04\x24", 5);         /* mov [rsp+rax+36], r10b */
    db_bytes(c, "\xFF\xC0", 2);
    db_jmp_to(c, cp_l);
    db_patch_here(c, cp_e);
    db_bytes(c, "\x83\xC3\x14", 3);                 /* total bytes = 20 (ChangeGC) + ebx */
    db_bytes(c, "\x48\x89\xE7\x89\xDE", 5);
    db_call_to(c, wr_off);
    db_patch_here(c, tx_empty);
    db_bytes(c, "\x48\x81\xC4\x30\x01\x00\x00\x5B\xC3", 9);

    /* cz_ui_set_text(ecx=wid, rdx=ptr, r8=len) — same internal ABI as PE64 */
    out->set_text_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_loop = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t st_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t st_found = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20", 4);
    db_bytes(c, "\x49\x81\xC2\x00\x01\x00\x00", 7);
    db_bytes(c, "\xFF\xC0", 2);
    db_jmp_to(c, st_loop);
    db_patch_here(c, st_found);
    db_bytes(c, "\x49\x81\xF8\xFF\x00\x00\x00", 7);
    size_t st_lok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x41\xB8\xFF\x00\x00\x00", 6);
    db_patch_here(c, st_lok);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_cp = c->len;
    db_bytes(c, "\x4C\x39\xC0", 3);
    size_t st_cp_end = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8A\x0C\x02", 3);
    db_bytes(c, "\x41\x88\x0C\x02", 4);
    db_bytes(c, "\x48\xFF\xC0", 3);
    db_jmp_to(c, st_cp);
    db_patch_here(c, st_cp_end);
    db_bytes(c, "\x41\xC6\x04\x02\x00", 5);
    db_patch_here(c, st_done);
    db_u8(c, 0xC3);

    /* lx_paint() */
    *paint_off_out = c->len;
    db_bytes(c, "\x53\x41\x54\x41\x55\x41\x56", 7); /* push rbx,r12,r13,r14 (4 pushes + ret = 8B -> sub rsp, 8) */
    db_bytes(c, "\x48\x83\xEC\x08", 4);
    /* Clear background */
    db_bytes(c, "\x31\xFF\x31\xF6", 4);
    db_u8(c, 0xBA); db_u32(c, (uint32_t)(ul->width + 200));
    db_u8(c, 0xB9); db_u32(c, (uint32_t)(ul->height + 200));
    db_bytes(c, "\x41\xB8", 2); db_u32(c, bg_rgb);
    db_bytes(c, "\x41\xB9\x46\x00\x00\x00", 6); /* PolyFillRectangle */
    db_call_to(c, box_off);

    db_bytes(c, "\x49\x8D\x1C\x24", 4); /* ignore */
    c->len -= 4;
    db_bytes(c, "\x4C\x8D\x25", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x2D", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xF6", 3); /* r14d = 0 */
    size_t p_loop = c->len;
    db_bytes(c, "\x41\x81\xFE", 3); db_u32(c, ul->count);
    size_t p_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x8B\x04\x24", 4); /* eax = kind */
    db_bytes(c, "\x83\xF8\x03", 3);
    size_t p_lbl = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x04", 3);
    size_t p_btn = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x05", 3);
    size_t p_inp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x06", 3);
    size_t p_chk = db_jcc_rel32(c, 0x84);
    size_t p_next1 = db_jmp_rel32(c);

    /* LABEL */
    db_patch_here(c, p_lbl);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x83\xC6\x10\x4C\x89\xEA", 16);
    db_bytes(c, "\x41\x8B\x4C\x24\x18", 5); /* fg = rgb */
    db_bytes(c, "\x41\xB8", 2); db_u32(c, bg_rgb);
    db_call_to(c, txt_off);
    size_t p_next2 = db_jmp_rel32(c);

    /* BUTTON / INPUT */
    db_patch_here(c, p_btn);
    db_bytes(c, "\xBB", 1); db_u32(c, btn_rgb);
    size_t do_bi = db_jmp_rel32(c);
    db_patch_here(c, p_inp);
    db_bytes(c, "\xBB", 1); db_u32(c, inp_rgb);
    db_patch_here(c, do_bi);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x41\x8B\x54\x24\x10\x41\x8B\x4C\x24\x14", 20);
    db_bytes(c, "\x41\x89\xD8\x41\xB9\x46\x00\x00\x00", 9);
    db_call_to(c, box_off);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x41\x8B\x54\x24\x10\x41\x8B\x4C\x24\x14", 20);
    db_bytes(c, "\x41\xFF\xCA", 3); /* ignore */
    c->len -= 3;
    db_bytes(c, "\xFF\xCA\xFF\xC9", 4); /* w-1, h-1 */
    db_bytes(c, "\x41\xB8", 2); db_u32(c, brd_rgb);
    db_bytes(c, "\x41\xB9\x43\x00\x00\x00", 6); /* PolyRectangle */
    db_call_to(c, box_off);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x83\xC7\x0A\x41\x8B\x74\x24\x0C\x83\xC6\x14\x4C\x89\xEA", 19);
    db_bytes(c, "\x41\x8B\x4C\x24\x18\x41\x89\xD8", 8);
    db_call_to(c, txt_off);
    size_t p_next3 = db_jmp_rel32(c);

    /* CHECKBOX */
    db_patch_here(c, p_chk);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x83\xC6\x04\xBA\x10\x00\x00\x00\xB9\x10\x00\x00\x00", 23);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, btn_rgb);
    db_bytes(c, "\x41\xF6\x44\x24\x1C\x01", 6);
    size_t ck_off = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, acc_rgb);
    db_patch_here(c, ck_off);
    db_bytes(c, "\x41\xB9\x46\x00\x00\x00", 6);
    db_call_to(c, box_off);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x83\xC7\x18\x41\x8B\x74\x24\x0C\x83\xC6\x10\x4C\x89\xEA", 19);
    db_bytes(c, "\x41\x8B\x4C\x24\x18", 5);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, bg_rgb);
    db_call_to(c, txt_off);

    db_patch_here(c, p_next1); db_patch_here(c, p_next2); db_patch_here(c, p_next3);
    db_bytes(c, "\x49\x83\xC4\x20", 4);
    db_bytes(c, "\x49\x81\xC5\x00\x01\x00\x00", 7);
    db_bytes(c, "\x41\xFF\xC6", 3);
    db_jmp_to(c, p_loop);
    db_patch_here(c, p_done);
    db_bytes(c, "\x48\x83\xC4\x08\x41\x5E\x41\x5D\x41\x5C\x5B\xC3", 12);

    /* cz_ui_mark_dirty(ecx=wid) -> lx_paint() */
    out->mark_dirty_off = c->len;
    db_jmp_to(c, *paint_off_out);

    /* cz_ui_run() -> eax */
    out->run_off = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x48\x81\xEC\x40\x01\x00\x00", 18); /* 5 pushes + 320B frame (16B aligned!) */
    /* socket(AF_UNIX=1, SOCK_STREAM=1, 0) */
    db_bytes(c, "\xBF\x01\x00\x00\x00\xBE\x01\x00\x00\x00\x31\xD2\xB8\x29\x00\x00\x00\x0F\x05", 19);
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t sk_ok = db_jcc_rel32(c, 0x89);
    db_bytes(c, "\xB8\x02\x00\x00\x00", 5);
    size_t run_ret = db_jmp_rel32(c);
    db_patch_here(c, sk_ok);
    db_bytes(c, "\x48\x89\xC3", 3); /* rbx = fd */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x18", 3);
    /* connect(fd, &sockaddr_un, 21) */
    db_bytes(c, "\x48\x89\xDF", 3);
    db_bytes(c, "\x48\x8D\x35", 3); fix_push(fixes, FIX_LEA_LX_SOCK, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xBA\x15\x00\x00\x00\xB8\x2A\x00\x00\x00\x0F\x05", 12);
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t cn_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xB8\x03\x00\x00\x00", 5);
    size_t run_cls = db_jmp_rel32(c);
    db_patch_here(c, cn_ok);
    /* Send X11 setup request (12 bytes little-endian v11.0; tries /tmp/.Xauthority MIT-MAGIC-COOKIE-1 if present) */
    db_bytes(c, "\x48\xC7\xC7\x9C\xFF\xFF\xFF", 7); /* AT_FDCWD */
    db_bytes(c, "\x48\x8D\x35", 3); fix_push(fixes, FIX_LEA_LX_XAUTH, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xD2\x45\x31\xD2\xB8\x01\x01\x00\x00\x0F\x05", 12); /* openat */
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t no_auth = db_jcc_rel32(c, 0x88);
    db_bytes(c, "\x49\x89\xC4", 3); /* r12 = afd */
    db_bytes(c, "\x48\x89\xC7\x48\x8D\xB5", 6); db_u32(c, (uint32_t)-300); /* [rbp-300] buf 256B */
    db_bytes(c, "\xBA\x00\x01\x00\x00\x31\xC0\x0F\x05", 9); /* read */
    db_bytes(c, "\x49\x89\xC5", 3); /* r13 = nread */
    db_bytes(c, "\x4C\x89\xE7\xB8\x03\x00\x00\x00\x0F\x05", 10); /* close(afd) */
    /* Scan for "MIT-MAGIC-COOKIE-1" (18 bytes) followed by 0x00, 0x10 + 16B cookie */
    db_bytes(c, "\x49\x83\xFD\x24", 4);
    size_t no_auth2 = db_jcc_rel32(c, 0x8C);
    db_bytes(c, "\x49\x83\xED\x24\x45\x31\xE4", 7); /* r12 = 0, r13 = nread - 36 */
    size_t sc_loop = c->len;
    db_bytes(c, "\x4D\x39\xEC", 3);
    size_t no_auth3 = db_jcc_rel32(c, 0x8F);
    db_bytes(c, "\x48\x8D\xBD", 3); db_u32(c, (uint32_t)-300);
    db_bytes(c, "\x4C\x01\xE7", 3);
    db_bytes(c, "\x81\x3F\x4D\x49\x54\x2D", 6); /* "MIT-" */
    size_t sc_next = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x66\x81\x7F\x12\x00\x10", 6); /* cookie len == 16 BE */
    size_t sc_next2 = db_jcc_rel32(c, 0x85);
    /* Build 48B auth packet at [rsp+0..47] */
    db_bytes(c, "\x31\xC0", 2);
    for (int z = 0; z < 6; z++) { db_bytes(c, "\x48\x89\x44\x24", 4); db_u8(c, (uint8_t)(z * 8)); }
    db_bytes(c, "\xC7\x04\x24\x6C\x00\x0B\x00", 7);
    db_bytes(c, "\x66\xC7\x44\x24\x06\x12\x00\x66\xC7\x44\x24\x08\x10\x00", 14);
    db_bytes(c, "\x48\x8B\x07\x48\x89\x44\x24\x0C\x48\x8B\x47\x08\x48\x89\x44\x24\x14\x66\x8B\x47\x10\x66\x89\x44\x24\x1C", 26);
    db_bytes(c, "\x48\x8B\x47\x14\x48\x89\x44\x24\x20\x48\x8B\x47\x1C\x48\x89\x44\x24\x28", 18);
    db_bytes(c, "\x48\x89\xE7\xBE\x30\x00\x00\x00", 8);
    db_call_to(c, wr_off);
    size_t sent_setup = db_jmp_rel32(c);
    db_patch_here(c, sc_next); db_patch_here(c, sc_next2);
    db_bytes(c, "\x49\xFF\xC4", 3);
    db_jmp_to(c, sc_loop);

    db_patch_here(c, no_auth); db_patch_here(c, no_auth2); db_patch_here(c, no_auth3);
    db_bytes(c, "\x48\xC7\x04\x24\x6C\x00\x0B\x00\xC7\x44\x24\x08\x00\x00\x00\x00", 16);
    db_bytes(c, "\x48\x89\xE7\xBE\x0C\x00\x00\x00", 8);
    db_call_to(c, wr_off);
    db_patch_here(c, sent_setup);

    /* Read 8B setup header at [rsp] */
    db_bytes(c, "\x48\x89\xE7\xBE\x08\x00\x00\x00", 8);
    db_call_to(c, rd_off);
    db_bytes(c, "\x85\xC0", 2);
    size_t sh_fail1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\x3C\x24\x01", 4);
    size_t sh_fail2 = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x0F\xB7\x74\x24\x06\xC1\xE6\x02", 8); /* esi = slen */
    db_bytes(c, "\x41\x89\xF4", 3); /* r12d = slen */
    db_bytes(c, "\x81\xFE\x00\x40\x00\x00", 6);
    size_t sl_ok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\xBE\x00\x40\x00\x00", 5);
    db_patch_here(c, sl_ok);
    db_bytes(c, "\x41\x29\xF4", 3); /* r12d = rem */
    db_bytes(c, "\x48\x8D\x3D", 3); fix_push(fixes, FIX_LEA_LX_SETUP, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_call_to(c, rd_off);
    /* Drain remaining setup bytes if > 16384 */
    size_t dr_l = c->len;
    db_bytes(c, "\x45\x85\xE4", 3);
    size_t dr_e = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x44\x89\xE6\x81\xFE\x00\x01\x00\x00", 9);
    size_t dc_ok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\xBE\x00\x01\x00\x00", 5);
    db_patch_here(c, dc_ok);
    db_bytes(c, "\x41\x29\xF4", 3);
    db_bytes(c, "\x48\x8D\xBD", 3); db_u32(c, (uint32_t)-300);
    db_call_to(c, rd_off);
    db_jmp_to(c, dr_l);
    db_patch_here(c, dr_e);

    /* Parse rid_base, root_win, root_vis, root_depth from g_lx_setup */
    db_bytes(c, "\x4C\x8D\x2D", 3); fix_push(fixes, FIX_LEA_LX_SETUP, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x8B\x65\x04", 4);         /* r12d = rid_base */
    db_bytes(c, "\x41\x0F\xB7\x45\x10", 5);     /* eax = vlen */
    db_bytes(c, "\x83\xC0\x03\x83\xE0\xFC", 6);
    db_bytes(c, "\x41\x0F\xB6\x4D\x15", 5);     /* ecx = nfmt */
    db_bytes(c, "\xC1\xE1\x03\x01\xC8\x83\xC0\x20", 8);
    db_bytes(c, "\x49\x01\xC5", 3);             /* r13 = screen ptr */
    db_bytes(c, "\x44\x89\xE0\x83\xC8\x01", 6); /* eax = win_id */
    db_bytes(c, "\x44\x89\xE1\x83\xC9\x02", 6); /* ecx = gc_id */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\x89\x42\x08\x41\x89\x4A\x0C", 8);
    /* CreateWindow(40B) at [rsp+0..39] + CreateGC(16B) at [rsp+40..55] + MapWindow(8B) at [rsp+56..63] */
    db_bytes(c, "\x31\xD2", 2);
    for (int z = 0; z < 8; z++) { db_bytes(c, "\x48\x89\x54\x24", 4); db_u8(c, (uint8_t)(z * 8)); }
    db_bytes(c, "\xC6\x04\x24\x01", 4);             /* CreateWindow */
    db_bytes(c, "\x45\x0F\xB6\x55\x26\x88\x54\x24\x01", 9); /* depth */
    db_bytes(c, "\x66\xC7\x44\x24\x02\x0A\x00", 7); /* len=10 */
    db_bytes(c, "\x89\x44\x24\x04", 4);             /* win_id */
    db_bytes(c, "\x45\x8B\x55\x00\x44\x89\x54\x24\x08", 9); /* root_win */
    db_bytes(c, "\x66\xC7\x44\x24\x10", 5); db_u16(c, (uint16_t)ul->width);
    db_bytes(c, "\x66\xC7\x44\x24\x12", 5); db_u16(c, (uint16_t)ul->height);
    db_bytes(c, "\x66\xC7\x44\x24\x16\x01\x00", 7); /* InputOutput */
    db_bytes(c, "\x45\x8B\x55\x20\x44\x89\x54\x24\x18", 9); /* root_vis */
    db_bytes(c, "\xC7\x44\x24\x1C\x02\x08\x00\x00", 8); /* CWBackPixel|CWEventMask */
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, bg_rgb);
    db_bytes(c, "\xC7\x44\x24\x24\x0C\x80\x02\x00", 8); /* ButtonPress|Release|Exposure|StructureNotify */
    /* CreateGC at [rsp+40] */
    db_bytes(c, "\xC7\x44\x24\x28\x37\x00\x04\x00", 8);
    db_bytes(c, "\x89\x4C\x24\x2C", 4); /* gc_id */
    db_bytes(c, "\x89\x44\x24\x30", 4); /* win_id */
    /* Send CreateWindow + CreateGC (56 bytes) */
    db_bytes(c, "\x48\x89\xE7\xBE\x38\x00\x00\x00", 8);
    db_call_to(c, wr_off);
    /* on_load() before MapWindow */
    if (ul->load_fn_idx >= 0) {
        db_u8(c, 0xE8);
        fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->load_fn_idx);
        db_u32(c, 0);
    }
    /* MapWindow(8B) */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\x8B\x42\x08", 4);
    db_bytes(c, "\xC7\x04\x24\x08\x00\x02\x00\x89\x44\x24\x04", 11);
    db_bytes(c, "\x48\x89\xE7\xBE\x08\x00\x00\x00", 8);
    db_call_to(c, wr_off);

    /* Event loop (32B X11 events at [rsp]) */
    size_t ev_loop = c->len;
    db_bytes(c, "\x48\x89\xE7\xBE\x20\x00\x00\x00", 8);
    db_call_to(c, rd_off);
    db_bytes(c, "\x85\xC0", 2);
    size_t ev_end = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x0F\xB6\x04\x24\x24\x7F", 6); /* eax = ev[0] & 0x7F */
    db_bytes(c, "\x3C\x0C", 2);                 /* Expose */
    size_t ev_not_exp = db_jcc_rel32(c, 0x85);
    db_call_to(c, *paint_off_out);
    db_jmp_to(c, ev_loop);

    db_patch_here(c, ev_not_exp);
    db_bytes(c, "\x3C\x11", 2);                 /* DestroyNotify */
    size_t ev_not_des = db_jcc_rel32(c, 0x85);
    size_t ev_bye = db_jmp_rel32(c);

    db_patch_here(c, ev_not_des);
    db_bytes(c, "\x3C\x05", 2);                 /* ButtonRelease */
    size_t ev_not_br = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x44\x0F\xBF\x64\x24\x18", 6); /* r12d = mx */
    db_bytes(c, "\x44\x0F\xBF\x6C\x24\x1A", 6); /* r13d = my */
    db_bytes(c, "\x4C\x8D\x35", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 6) continue;
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)lf->x);
        size_t m1 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)(lf->x + lf->w));
        size_t m2 = db_jcc_rel32(c, 0x8D);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)lf->y);
        size_t m3 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)(lf->y + lf->h));
        size_t m4 = db_jcc_rel32(c, 0x8D);
        if (lf->kind == 6) { db_bytes(c, "\x41\x83\xB6", 3); db_u32(c, i * 32u + 28u); db_u8(c, 1); }
        if (lf->event_fn_idx >= 0) {
            db_u8(c, 0xE8);
            fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)lf->event_fn_idx);
            db_u32(c, 0);
        }
        db_call_to(c, *paint_off_out);
        db_jmp_to(c, ev_loop);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    db_patch_here(c, ev_not_br);
    db_jmp_to(c, ev_loop);

    db_patch_here(c, sh_fail1); db_patch_here(c, sh_fail2);
    db_bytes(c, "\xB8\x05\x00\x00\x00", 5);
    size_t run_cls2 = db_jmp_rel32(c);
    db_patch_here(c, ev_end); db_patch_here(c, ev_bye);
    db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, run_cls); db_patch_here(c, run_cls2);
    db_bytes(c, "\x49\x89\xC4\x48\x89\xDF\xB8\x03\x00\x00\x00\x0F\x05\x4C\x89\xE0", 16);
    db_patch_here(c, run_ret);
    db_bytes(c, "\x48\x81\xC4\x40\x01\x00\x00\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 16);
}

bool direct_emit_elf64_x64(const IrModule *mod, DirectBin *out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    if (!mod || (mod->main_func_index < 0 && mod->ui_doc == NULL)) return false;

    DirectBin code; memset(&code, 0, sizeof(code));
    FixList fixes; memset(&fixes, 0, sizeof(fixes));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    DirectUiLayout ui_layout;
    bool has_ui = build_direct_ui_layout(mod, &ui_layout);
    FmtStubOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    UiStubOffs ui_offs; memset(&ui_offs, 0, sizeof(ui_offs));
    size_t lx_paint_off = 0;

    /* _start at VA 0x401000 */
    db_u8(&code, 0x31); db_u8(&code, 0xED);                         /* xor ebp, ebp */
    db_u8(&code, 0x48); db_u8(&code, 0x83); db_u8(&code, 0xE4); db_u8(&code, 0xF0); /* and rsp, -16 */
    if (mod->main_func_index >= 0) {
        db_u8(&code, 0xE8);
        fix_push(&fixes, FIX_CALL_FN, code.len, code.len + 4u, 0, (uint32_t)mod->main_func_index);
        db_u32(&code, 0);
    } else {
        db_u8(&code, 0xE8);
        fix_push(&fixes, FIX_CALL_UI_RUN, code.len, code.len + 4u, 0, 0);
        db_u32(&code, 0);
    }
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
    db_bytes(&code, "\x49\x89\xD2\x48\x89\xF2\x48\x89\xFE\x48\xC7\xC7\x9C\xFF\xFF\xFF\xB8\x01\x01\x00\x00\x0F\x05\xC3", 24);
    size_t stub_close = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 3u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_mmap = code.len;
    db_bytes(&code, "\x49\x89\xCA\xB8\x09\x00\x00\x00\x0F\x05\xC3", 11);
    size_t stub_munmap = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 11u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_exit = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 60u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0x0F); db_u8(&code, 0x0B);

    emit_fmt_stubs(&code, &fixes, &fmt_offs);
    if (has_ui) emit_direct_lx_ui_stubs(&code, &fixes, &ui_layout, &ui_offs, &lx_paint_off);

    bool ok = emit_direct_code(mod, false, &code, &fixes, fn_offs, lbl_offs, diags);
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
    uint64_t rt_true_va = ro_va + ro.len;
    db_bytes(&ro, "true", 4);
    uint64_t rt_false_va = ro_va + ro.len;
    db_bytes(&ro, "false", 5);
    uint64_t lx_sock_va = 0, lx_xauth_va = 0;
    if (has_ui) {
        lx_sock_va = ro_va + ro.len;
        db_u16(&ro, 1u); /* AF_UNIX */
        db_bytes(&ro, "/tmp/.X11-unix/X0\0", 18);
        lx_xauth_va = ro_va + ro.len;
        db_bytes(&ro, "/tmp/.Xauthority\0", 17);
    }

    size_t rw_file_off = ro_file_off + align_up(ro.len, 0x1000u);
    uint64_t rw_va = ro_va + align_up(ro.len, 0x1000u);
    DirectBin rw; memset(&rw, 0, sizeof(rw));
    uint64_t *glob_vas = (uint64_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = rw_va + rw.len;
        db_u64(&rw, mod->globals[i].init_u64);
    }
    uint64_t ui_nodes_va = 0, ui_texts_va = 0;
    if (has_ui) {
        db_pad_to(&rw, 8u);
        ui_nodes_va = rw_va + rw.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const DirectUiLeaf *lf = &ui_layout.leaves[i];
            db_u32(&rw, (uint32_t)lf->kind);
            db_u32(&rw, (uint32_t)lf->widget_id);
            db_u32(&rw, (uint32_t)lf->x);
            db_u32(&rw, (uint32_t)lf->y);
            db_u32(&rw, (uint32_t)lf->w);
            db_u32(&rw, (uint32_t)lf->h);
            db_u32(&rw, lf->rgb);
            db_u32(&rw, (uint32_t)lf->flags);
        }
        ui_texts_va = rw_va + rw.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            db_bytes(&rw, ui_layout.leaves[i].text, 256u);
        }
    }
    size_t rw_filesz = rw.len;
    uint64_t fmt_pos_va = rw_va + align_up(rw.len, 8u);
    uint64_t fmt_buf_va = fmt_pos_va + 8u;
    uint64_t lx_state_va = fmt_buf_va + 16384u;
    uint64_t lx_setup_va = lx_state_va + 32u;
    size_t rw_memsz = align_up(rw.len, 8u) + 8u + 16384u + 32u + (has_ui ? 16384u : 0u);

    for (size_t i = 0; i < fixes.count; i++) {
        const Fixup *fx = &fixes.items[i];
        int64_t target_va = 0;
        if (fx->kind == FIX_JMP_LABEL)         target_va = (int64_t)(text_va + lbl_offs[fx->fn_idx][fx->target_id]);
        else if (fx->kind == FIX_CALL_FN)      target_va = (int64_t)(text_va + fn_offs[fx->target_id]);
        else if (fx->kind == FIX_LEA_STR)      target_va = (int64_t)str_vas[fx->target_id];
        else if (fx->kind == FIX_LEA_GLOBAL)   target_va = (int64_t)glob_vas[fx->target_id];
        else if (fx->kind == FIX_LEA_FMT_POS)  target_va = (int64_t)fmt_pos_va;
        else if (fx->kind == FIX_LEA_FMT_BUF)  target_va = (int64_t)fmt_buf_va;
        else if (fx->kind == FIX_LEA_RT_TRUE)  target_va = (int64_t)rt_true_va;
        else if (fx->kind == FIX_LEA_RT_FALSE) target_va = (int64_t)rt_false_va;
        else if (fx->kind == FIX_CALL_FMT_BEGIN)  target_va = (int64_t)(text_va + fmt_offs.begin_off);
        else if (fx->kind == FIX_CALL_FMT_STR)    target_va = (int64_t)(text_va + fmt_offs.str_off);
        else if (fx->kind == FIX_CALL_FMT_INT)    target_va = (int64_t)(text_va + fmt_offs.int_off);
        else if (fx->kind == FIX_CALL_FMT_FINISH) target_va = (int64_t)(text_va + fmt_offs.fin_off);
        else if (fx->kind == FIX_CALL_UI_SET_TEXT)   target_va = (int64_t)(text_va + ui_offs.set_text_off);
        else if (fx->kind == FIX_CALL_UI_MARK_DIRTY) target_va = (int64_t)(text_va + ui_offs.mark_dirty_off);
        else if (fx->kind == FIX_CALL_UI_RUN)     target_va = (int64_t)(text_va + ui_offs.run_off);
        else if (fx->kind == FIX_LEA_UI_NODES)    target_va = (int64_t)ui_nodes_va;
        else if (fx->kind == FIX_LEA_UI_TEXTS)    target_va = (int64_t)ui_texts_va;
        else if (fx->kind == FIX_LEA_LX_STATE)    target_va = (int64_t)lx_state_va;
        else if (fx->kind == FIX_LEA_LX_SETUP)    target_va = (int64_t)lx_setup_va;
        else if (fx->kind == FIX_LEA_LX_SOCK)     target_va = (int64_t)lx_sock_va;
        else if (fx->kind == FIX_LEA_LX_XAUTH)    target_va = (int64_t)lx_xauth_va;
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
        db_u64(out, 0u);
        db_u32(out, 0u);
        db_u16(out, 64u);
        db_u16(out, 56u);
        db_u16(out, 3u);            /* e_phnum (RX text + R rodata + RW data/bss) */
        db_u16(out, 0u); db_u16(out, 0u); db_u16(out, 0u);
        /* PT_LOAD 1: .text (PF_R | PF_X = 5) */
        db_u32(out, 1u); db_u32(out, 5u);
        db_u64(out, text_file_off); db_u64(out, text_va); db_u64(out, text_va);
        db_u64(out, code.len); db_u64(out, code.len); db_u64(out, 0x1000u);
        /* PT_LOAD 2: .rodata (PF_R = 4) */
        db_u32(out, 1u); db_u32(out, 4u);
        db_u64(out, ro_file_off); db_u64(out, ro_va); db_u64(out, ro_va);
        db_u64(out, ro.len ? ro.len : 1u); db_u64(out, ro.len ? ro.len : 1u); db_u64(out, 0x1000u);
        /* PT_LOAD 3: .data/.bss (PF_R | PF_W = 6) */
        db_u32(out, 1u); db_u32(out, 6u);
        db_u64(out, rw_file_off); db_u64(out, rw_va); db_u64(out, rw_va);
        db_u64(out, rw_filesz); db_u64(out, rw_memsz); db_u64(out, 0x1000u);

        db_pad_to(out, text_file_off);
        db_bytes(out, code.data, code.len);
        db_pad_to(out, ro_file_off);
        db_bytes(out, ro.data, ro.len);
        db_pad_to(out, rw_file_off);
        if (rw_filesz > 0) db_bytes(out, rw.data, rw_filesz);
    }

    free(str_vas);
    free(glob_vas);
    direct_bin_destroy(&rw);
    direct_bin_destroy(&ro);
cleanup:
    free(ui_layout.leaves);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fixes.items);
    direct_bin_destroy(&code);
    return ok;
}
