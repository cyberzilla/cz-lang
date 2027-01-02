#include "direct_x86_int.h"
#include "regalloc.h"

/*
 * Shared IA-32 (x86-32 + SSE2) IR-to-machine-code emitter.
 * Internal calling convention: cdecl,
 *   - <=4B return in eax; i64/u64 return in edx:eax; f32/f64 return in xmm0
 *   - aggregates (struct/array/enum/str/slice): hidden first param [ebp+8] = sret pointer
 *   - aggregate args passed by pointer (4B); i64/u64/f64 args pushed as 8B (lo, hi)
 * External calls:
 *   - is_win_stdcall = true  -> callee cleans stack (Win32 DLLs)
 *   - is_win_stdcall = false -> caller cleans stack (Linux cdecl .so / int 0x80 stubs)
 */

void x32_fix_push(X32FixList *fl, X32FixKind kind, size_t off, uint32_t fn_idx, uint32_t target) {
    if (fl->count == fl->cap) {
        size_t nc = fl->cap ? fl->cap * 2u : 256u;
        X32Fix *g = (X32Fix *)realloc(fl->items, nc * sizeof(X32Fix));
        if (!g) { fl->oom = true; return; }
        fl->items = g; fl->cap = nc;
    }
    X32Fix *fx = &fl->items[fl->count++];
    fx->kind = kind; fx->off = off; fx->fn_idx = fn_idx; fx->target = target;
}

static uint32_t x32_size(const Type *t) {
    if (!t) return 4u;
    if (t->kind == TY_PTR || t->kind == TY_TYPED_PTR || t->kind == TY_ISIZE ||
        t->kind == TY_USIZE || t->kind == TY_NULL) return 4u;
    if (t->kind == TY_STR || t->kind == TY_SLICE) return 8u;
    return t->size > 0 ? t->size : 1u;
}

static bool x32_is_agg(const Type *t) {
    return t && (t->kind == TY_STRUCT || t->kind == TY_ARRAY || t->kind == TY_ENUM ||
                 t->kind == TY_STR || t->kind == TY_SLICE);
}

static bool x32_is_i64(const Type *t) {
    return t && (t->kind == TY_I64 || t->kind == TY_U64);
}

static bool x32_is_f64(const Type *t) {
    return t && t->kind == TY_F64;
}

static bool x32_is_f32(const Type *t) {
    return t && t->kind == TY_F32;
}

static void x32_call_h(DirectBin *c, X32FixList *fl, X32HelperId h) {
    db_u8(c, 0xE8u);
    x32_fix_push(fl, X32F_CALL_HELPER, c->len, 0, (uint32_t)h);
    db_u32(c, 0);
}

static void x32_mov_imm_sym(DirectBin *c, X32FixList *fl, uint8_t reg, X32SymId s) {
    db_u8(c, (uint8_t)(0xB8u + reg));
    x32_fix_push(fl, X32F_ABS_SYM, c->len, 0, (uint32_t)s);
    db_u32(c, 0);
}

/* Emit unsigned 64-bit div/mod: cdecl(a_lo, a_hi, b_lo, b_hi) -> edx:eax */
static void x32_emit_udivmod(DirectBin *c, bool want_rem) {
    /* [ebp+8]=alo, [ebp+12]=ahi, [ebp+16]=blo, [ebp+20]=bhi
       edi:esi = rem, ebx:ecx = quot, [ebp-4]=cnt=64 */
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x51", 7); /* push ebp,ebx,esi,edi,ecx */
    db_bytes(c, "\x8B\x45\x10\x0B\x45\x14", 6);     /* mov eax, blo; or eax, bhi */
    size_t j_nz = c->len; db_bytes(c, "\x75\x00", 2);
    db_bytes(c, "\x31\xC0\x31\xD2", 4);
    size_t j_zret = c->len; db_bytes(c, "\xEB\x00", 2);
    c->data[j_nz + 1u] = (uint8_t)(c->len - (j_nz + 2u));
    db_bytes(c, "\x31\xF6\x31\xFF", 4);             /* esi=rlo=0, edi=rhi=0 */
    db_bytes(c, "\x8B\x45\x08\x8B\x55\x0C", 6);     /* eax=alo, edx=ahi */
    db_bytes(c, "\xB9\x40\x00\x00\x00", 5);         /* ecx=64 */
    size_t loop = c->len;
    db_bytes(c, "\xD1\xE0\xD1\xD2\xD1\xD6\xD1\xD7", 8); /* shl eax,1; rcl edx,1; rcl esi,1; rcl edi,1 */
    db_bytes(c, "\x3B\x7D\x14", 3);                 /* cmp edi, bhi */
    size_t j_lt = c->len; db_bytes(c, "\x72\x00", 2);
    size_t j_gt = c->len; db_bytes(c, "\x77\x00", 2);
    db_bytes(c, "\x3B\x75\x10", 3);                 /* cmp esi, blo */
    size_t j_lt2 = c->len; db_bytes(c, "\x72\x00", 2);
    c->data[j_gt + 1u] = (uint8_t)(c->len - (j_gt + 2u));
    db_bytes(c, "\x2B\x75\x10\x1B\x7D\x14", 6);     /* sub esi, blo; sbb edi, bhi */
    db_bytes(c, "\x83\xC8\x01", 3);                 /* or eax, 1 */
    c->data[j_lt + 1u] = (uint8_t)(c->len - (j_lt + 2u));
    c->data[j_lt2 + 1u] = (uint8_t)(c->len - (j_lt2 + 2u));
    db_bytes(c, "\x49\x75", 2); db_u8(c, (uint8_t)((int32_t)loop - (int32_t)(c->len + 1u)));
    if (want_rem) db_bytes(c, "\x89\xF0\x89\xFA", 4); /* mov eax, esi; mov edx, edi */
    c->data[j_zret + 1u] = (uint8_t)(c->len - (j_zret + 2u));
    db_bytes(c, "\x59\x5F\x5E\x5B\x5D\xC3", 6);
}

static void x32_emit_sdivmod_clean(DirectBin *c, X32FixList *fl, bool want_rem) {
    db_bytes(c, "\x55\x89\xE5\x53\x56", 5);
    db_bytes(c, "\x31\xDB", 2);                     /* ebx = 0 */
    db_bytes(c, "\x8B\x45\x08\x8B\x55\x0C", 6);     /* eax=alo, edx=ahi */
    db_bytes(c, "\x85\xD2", 2);
    size_t a_pos = c->len; db_bytes(c, "\x79\x00", 2);
    db_bytes(c, "\xF7\xD8\xF7\xD2\x83\xC0\x01\x83\xD2\x00\x83\xF3\x03", 13);
    c->data[a_pos + 1u] = (uint8_t)(c->len - (a_pos + 2u));
    db_bytes(c, "\x8B\x4D\x10\x8B\x75\x14", 6);     /* ecx=blo, esi=bhi */
    db_bytes(c, "\x85\xF6", 2);
    size_t b_pos = c->len; db_bytes(c, "\x79\x00", 2);
    db_bytes(c, "\xF7\xD9\xF7\xD6\x83\xC1\x01\x83\xD6\x00\x83\xF3\x01", 13);
    c->data[b_pos + 1u] = (uint8_t)(c->len - (b_pos + 2u));
    db_bytes(c, "\x56\x51\x52\x50", 4);             /* push bhi,blo,ahi,alo */
    x32_call_h(c, fl, want_rem ? X32H_MOD_U64 : X32H_DIV_U64);
    db_bytes(c, "\x83\xC4\x10", 3);
    db_bytes(c, "\xF6\xC3", 2); db_u8(c, want_rem ? 0x02u : 0x01u);
    size_t pos_r = c->len; db_bytes(c, "\x74\x00", 2);
    db_bytes(c, "\xF7\xD8\xF7\xD2\x83\xC0\x01\x83\xD2\x00", 10);
    c->data[pos_r + 1u] = (uint8_t)(c->len - (pos_r + 2u));
    db_bytes(c, "\x5E\x5B\x5D\xC3", 4);
}

static void x32_emit_shift64(DirectBin *c, int kind /* 0=shl, 1=shr, 2=sar */) {
    /* edx:eax shifted by cl (masked & 63) -> edx:eax */
    db_bytes(c, "\x83\xE1\x3F", 3);                 /* and ecx, 63 */
    db_bytes(c, "\x80\xF9\x20", 3);                 /* cmp cl, 32 */
    size_t j_ge = c->len; db_bytes(c, "\x73\x00", 2);
    if (kind == 0) db_bytes(c, "\x0F\xA5\xC2\xD3\xE0\xC3", 6);      /* shld edx,eax,cl; shl eax,cl; ret */
    else if (kind == 1) db_bytes(c, "\x0F\xAD\xD0\xD3\xEA\xC3", 6); /* shrd eax,edx,cl; shr edx,cl; ret */
    else db_bytes(c, "\x0F\xAD\xD0\xD3\xFA\xC3", 6);                /* shrd eax,edx,cl; sar edx,cl; ret */
    c->data[j_ge + 1u] = (uint8_t)(c->len - (j_ge + 2u));
    db_bytes(c, "\x80\xE9\x20", 3);                 /* sub cl, 32 */
    if (kind == 0) db_bytes(c, "\x89\xC2\xD3\xE2\x31\xC0\xC3", 7);
    else if (kind == 1) db_bytes(c, "\x89\xD0\xD3\xE8\x31\xD2\xC3", 7);
    else db_bytes(c, "\x89\xD0\xD3\xF8\xC1\xFA\x1F\xC3", 8);
}

static void x32_emit_fmt_helpers(DirectBin *c, X32FixList *fl, size_t h_offs[X32H_COUNT]) {
    /* fmt_begin(sret=[esp+4]): picks safe offset in 16KB ring buffer */
    h_offs[X32H_FMT_BEGIN] = c->len;
    db_bytes(c, "\x53", 1);
    x32_mov_imm_sym(c, fl, 0, X32S_FMT_POS);
    db_bytes(c, "\x8B\x18", 2);                     /* ebx = pos */
    db_bytes(c, "\x81\xFB\x00\x38\x00\x00", 6);     /* cmp ebx, 14336 */
    size_t fb_ok = db_jcc_rel32(c, 0x82);
    db_bytes(c, "\x31\xDB", 2);
    db_bytes(c, "\x89\x18", 2);
    db_patch_here(c, fb_ok);
    x32_mov_imm_sym(c, fl, 1, X32S_FMT_BUF);
    db_bytes(c, "\x01\xD9", 2);                     /* ecx = buf + pos */
    db_bytes(c, "\x8B\x44\x24\x08", 4);             /* eax = sret */
    db_bytes(c, "\x89\x08\xC7\x40\x04\x00\x00\x00\x00", 9); /* { ecx, 0 } */
    db_bytes(c, "\x5B\xC3", 2);

    /* fmt_str(sret=[esp+4], src_str_ptr=[esp+8]): appends up to 1024B */
    h_offs[X32H_FMT_STR] = c->len;
    db_bytes(c, "\x53\x56\x57", 3);
    db_bytes(c, "\x8B\x5C\x24\x10", 4);             /* ebx = sret */
    db_bytes(c, "\x8B\x54\x24\x14", 4);             /* edx = src_str */
    db_bytes(c, "\x8B\x32", 2);                     /* esi = src.ptr */
    db_bytes(c, "\x8B\x4A\x04", 3);                 /* ecx = src.len */
    db_bytes(c, "\x8B\x3B\x03\x7B\x04", 5);         /* edi = dst.ptr + dst.len */
    db_bytes(c, "\x81\xF9\x00\x04\x00\x00", 6);
    size_t fs_ok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\xB9\x00\x04\x00\x00", 5);
    db_patch_here(c, fs_ok);
    db_bytes(c, "\x01\x4B\x04", 3);                 /* dst.len += ecx */
    db_bytes(c, "\xF3\xA4", 2);                     /* rep movsb */
    db_bytes(c, "\x5F\x5E\x5B\xC3", 4);

    /* fmt_int(sret=[ebp+8], lo=[ebp+12], hi=[ebp+16], is_signed=[ebp+20], is_bool=[ebp+24]) */
    h_offs[X32H_FMT_INT] = c->len;
    /* [ebp+8]=sret, [ebp+12]=lo, [ebp+16]=hi, [ebp+20]=is_signed, [ebp+24]=is_bool */
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x83\xEC\x24", 9); /* tmp[32] at [ebp-44]; saved regs at [ebp-12..-1] */
    db_bytes(c, "\x8B\x5D\x08", 3);                         /* ebx = sret */
    db_bytes(c, "\x83\x7D\x18\x00", 4);             /* is_bool? */
    size_t fi_nb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\x7D\x0C\x00", 4);
    size_t fi_f = db_jcc_rel32(c, 0x84);
    x32_mov_imm_sym(c, fl, 6, X32S_RT_TRUE); db_bytes(c, "\xB9\x04\x00\x00\x00", 5);
    size_t fi_bc = db_jmp_rel32(c);
    db_patch_here(c, fi_f);
    x32_mov_imm_sym(c, fl, 6, X32S_RT_FALSE); db_bytes(c, "\xB9\x05\x00\x00\x00", 5);
    db_patch_here(c, fi_bc);
    db_bytes(c, "\x8B\x3B\x03\x7B\x04\x01\x4B\x04\xF3\xA4", 10);
    size_t fi_done = db_jmp_rel32(c);

    db_patch_here(c, fi_nb);
    db_bytes(c, "\x8B\x45\x0C\x8B\x55\x10", 6);     /* eax=lo, edx=hi */
    db_bytes(c, "\x83\x7D\x14\x00", 4);             /* is_signed? */
    size_t fi_pos = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x85\xD2", 2);
    size_t fi_pos2 = db_jcc_rel32(c, 0x89);
    db_bytes(c, "\x8B\x3B\x03\x7B\x04\xC6\x07\x2D\xFF\x43\x04", 11); /* emit '-' */
    db_bytes(c, "\xF7\xD8\xF7\xD2\x83\xC0\x01\x83\xD2\x00", 10);
    db_patch_here(c, fi_pos); db_patch_here(c, fi_pos2);
    db_bytes(c, "\x8D\x7D\xF0\x31\xF6", 5);         /* edi = ebp-16 (below saved ebx/esi/edi at -4/-8/-12) */
    size_t fi_l = c->len;
    db_bytes(c, "\x50\x52", 2);                     /* push lo(eax), hi(edx) */
    db_bytes(c, "\x6A\x00\x6A\x0A\x52\x50", 6);     /* push 0, 10, hi, lo */
    x32_call_h(c, fl, X32H_MOD_U64);
    db_bytes(c, "\x83\xC4\x10", 3);
    db_bytes(c, "\x04\x30\x4F\x88\x07\x46", 6);     /* digit -> [--edi], esi++ */
    db_bytes(c, "\x5A\x58", 2);                     /* pop hi(edx), lo(eax) */
    db_bytes(c, "\x6A\x00\x6A\x0A\x52\x50", 6);
    x32_call_h(c, fl, X32H_DIV_U64);
    db_bytes(c, "\x83\xC4\x10", 3);
    db_bytes(c, "\x89\xC1\x09\xD1", 4);
    size_t fi_nz = db_jcc_rel32(c, 0x85);
    size_t fi_end_l = db_jmp_rel32(c);
    db_patch_here(c, fi_nz);
    db_jmp_to(c, fi_l);
    db_patch_here(c, fi_end_l);
    db_bytes(c, "\x89\xF1\x89\xFE", 4);             /* ecx=esi, esi=edi */
    db_bytes(c, "\x8B\x3B\x03\x7B\x04\x01\x4B\x04\xF3\xA4", 10);
    db_patch_here(c, fi_done);
    db_bytes(c, "\x83\xC4\x24\x5F\x5E\x5B\x5D\xC3", 8);

    /* fmt_fin(sret=[esp+4]): NUL-terminate and advance FMT_POS */
    h_offs[X32H_FMT_FIN] = c->len;
    db_bytes(c, "\x53", 1);
    db_bytes(c, "\x8B\x44\x24\x08", 4);
    db_bytes(c, "\x8B\x18\x8B\x50\x04\xC6\x04\x13\x00", 9); /* buf[len] = 0 */
    db_bytes(c, "\x8D\x52\x01", 3);                         /* edx = len + 1 */
    x32_mov_imm_sym(c, fl, 1, X32S_FMT_POS);
    db_bytes(c, "\x01\x11\x5B\xC3", 4);
}

void x32_emit_helpers(DirectBin *c, X32FixList *fl, size_t h_offs[X32H_COUNT], bool needs_fmt_rt) {
    h_offs[X32H_DIV_U64] = c->len; x32_emit_udivmod(c, false);
    h_offs[X32H_MOD_U64] = c->len; x32_emit_udivmod(c, true);
    h_offs[X32H_DIV_I64] = c->len; x32_emit_sdivmod_clean(c, fl, false);
    h_offs[X32H_MOD_I64] = c->len; x32_emit_sdivmod_clean(c, fl, true);
    h_offs[X32H_SHL64]   = c->len; x32_emit_shift64(c, 0);
    h_offs[X32H_SHR64]   = c->len; x32_emit_shift64(c, 1);
    h_offs[X32H_SAR64]   = c->len; x32_emit_shift64(c, 2);
    if (needs_fmt_rt) x32_emit_fmt_helpers(c, fl, h_offs);
}

static uint8_t x32_phys_reg(int8_t ri) {
    /* 0 -> ebx(3), 1 -> esi(6), 2 -> edi(7) */
    if (ri == 0) return 3u;
    if (ri == 1) return 6u;
    if (ri == 2) return 7u;
    return 0xFFu;
}
static int8_t x32_rget(const RegAllocResult *ra, int32_t slot) {
    return (ra && ra->slot_reg && slot >= 0) ? ra->slot_reg[slot] : -1;
}
static void x32_emit_load_slot(DirectBin *c, int32_t off) {
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)off);
}
static void x32_emit_store_slot(DirectBin *c, int32_t off) {
    db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)off);
}
static void x32_ld32(DirectBin *c, const RegAllocResult *ra, int32_t slot, int32_t off) {
    uint8_t pr = x32_phys_reg(x32_rget(ra, slot));
    if (pr != 0xFFu) { db_u8(c, 0x89u); db_u8(c, (uint8_t)(0xC0u | (pr << 3))); } /* mov eax, pr */
    else x32_emit_load_slot(c, off);
}
static void x32_st32(DirectBin *c, const RegAllocResult *ra, int32_t slot, int32_t off) {
    uint8_t pr = x32_phys_reg(x32_rget(ra, slot));
    if (pr != 0xFFu) { db_u8(c, 0x89u); db_u8(c, (uint8_t)(0xC0u | pr)); } /* mov pr, eax */
    else x32_emit_store_slot(c, off);
}
static void x32_ld_ecx32(DirectBin *c, const RegAllocResult *ra, int32_t slot, int32_t off) {
    uint8_t pr = x32_phys_reg(x32_rget(ra, slot));
    if (pr != 0xFFu) { db_u8(c, 0x89u); db_u8(c, (uint8_t)(0xC1u | (pr << 3))); } /* mov ecx, pr */
    else { db_bytes(c, "\x8B\x8D", 2); db_u32(c, (uint32_t)off); }
}
static void x32_push32(DirectBin *c, const RegAllocResult *ra, int32_t slot, int32_t off) {
    uint8_t pr = x32_phys_reg(x32_rget(ra, slot));
    if (pr != 0xFFu) db_u8(c, (uint8_t)(0x50u + pr));
    else { db_bytes(c, "\xFF\xB5", 2); db_u32(c, (uint32_t)off); }
}
static void x32_cmp_eax32(DirectBin *c, const RegAllocResult *ra, int32_t slot, int32_t off) {
    uint8_t pr = x32_phys_reg(x32_rget(ra, slot));
    if (pr != 0xFFu) { db_u8(c, 0x39u); db_u8(c, (uint8_t)(0xC0u | (pr << 3))); } /* cmp eax, pr */
    else { db_bytes(c, "\x3B\x85", 2); db_u32(c, (uint32_t)off); }
}
static void x32_emit_load_slot64(DirectBin *c, int32_t off) {
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)off);
    db_bytes(c, "\x8B\x95", 2); db_u32(c, (uint32_t)(off + 4));
}
static void x32_emit_store_slot64(DirectBin *c, int32_t off) {
    db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)off);
    db_bytes(c, "\x89\x95", 2); db_u32(c, (uint32_t)(off + 4));
}

bool x32_emit_module(
    const IrModule *mod,
    bool is_win_stdcall,
    uint32_t opt_level,
    DirectBin *code,
    X32FixList *fl,
    size_t *fn_offs,
    size_t **lbl_offs,
    LineList *lines,
    DiagList *diags
) {
    (void)diags;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        fn_offs[fi] = code->len;
        lbl_offs[fi] = (size_t *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(size_t));
        bool ret_agg = x32_is_agg(fn->ret_type);
        RegAllocResult ra;
        memset(&ra, 0, sizeof(ra));
        if (opt_level > 0) (void)regalloc_linear_scan_ex(fn, 3u, false, &ra);
        int32_t *soff = (int32_t *)calloc(fn->slot_count ? fn->slot_count : 1u, sizeof(int32_t));
        int32_t frame = 32; /* [ebp-12..-1]=saved ebx/esi/edi, [ebp-32..-13]=scratch (CW/x87 temp) */
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            if (x32_rget(&ra, (int32_t)s) >= 0) { soff[s] = 0; continue; }
            uint32_t sz = x32_size(fn->slots[s].type);
            uint32_t al = (sz >= 8u) ? 8u : 4u;
            frame = (int32_t)align_up((size_t)frame + sz, al);
            soff[s] = -frame;
        }
        frame = (int32_t)align_up((size_t)frame + 16u, 16u);

        /* Allocate frame + scratch slots (touch stack pages every 4KB on Windows for _chkstk guard!) */
        db_bytes(code, "\x55\x89\xE5\x53\x56\x57", 6);
        if (!is_win_stdcall || frame <= 3800) {
            db_bytes(code, "\x81\xEC", 2); db_u32(code, (uint32_t)frame);
        } else {
            db_u8(code, 0xB9u); db_u32(code, (uint32_t)frame);
            size_t pg_l = code->len;
            db_bytes(code, "\x81\xF9\x00\x10\x00\x00", 6);
            size_t pg_d = db_jcc_rel32(code, 0x86);
            db_bytes(code, "\x81\xEC\x00\x10\x00\x00\x85\x04\x24\x81\xE9\x00\x10\x00\x00", 15);
            db_jmp_to(code, pg_l);
            db_patch_here(code, pg_d);
            db_bytes(code, "\x29\xCC", 2);
        }

        /* Copy incoming params from [ebp + 8 + ...] into local slots */
        int32_t poff = ret_agg ? 12 : 8;
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            if (!fn->slots[s].is_param) continue;
            const Type *pt = fn->slots[s].type;
            if (x32_is_agg(pt)) {
                uint32_t sz = x32_size(pt);
                db_bytes(code, "\x8B\xB5", 2); db_u32(code, (uint32_t)poff);
                db_bytes(code, "\x8D\xBD", 2); db_u32(code, (uint32_t)soff[s]);
                db_u8(code, 0xB9u); db_u32(code, sz);
                db_bytes(code, "\xF3\xA4", 2);
                poff += 4;
            } else if (x32_is_i64(pt) || x32_is_f64(pt)) {
                db_bytes(code, "\x8B\x85", 2); db_u32(code, (uint32_t)poff);
                db_bytes(code, "\x8B\x95", 2); db_u32(code, (uint32_t)(poff + 4));
                x32_emit_store_slot64(code, soff[s]);
                poff += 8;
            } else {
                db_bytes(code, "\x8B\x85", 2); db_u32(code, (uint32_t)poff);
                x32_emit_store_slot(code, soff[s]);
                poff += 4;
            }
        }

        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *in = &fn->instrs[i];
            if (lines && in->line > 0) line_push(lines, code->len, in->line);
            const Type *dt = (in->dst >= 0 && (uint32_t)in->dst < fn->slot_count) ? fn->slots[in->dst].type : in->type;
            const Type *st = in->src_type ? in->src_type : ((in->a >= 0 && (uint32_t)in->a < fn->slot_count) ? fn->slots[in->a].type : in->type);
            int32_t sd = (in->dst >= 0) ? soff[in->dst] : 0;
            int32_t sa = (in->a >= 0) ? soff[in->a] : 0;
            int32_t sb = (in->b >= 0) ? soff[in->b] : 0;

            switch (in->op) {
                case IR_NOP: break;
                case IR_LABEL:
                    if (in->label_id < fn->label_count) lbl_offs[fi][in->label_id] = code->len;
                    break;
                case IR_CONST_INT:
                case IR_CONST_BOOL:
                case IR_CONST_NULL:
                    if (x32_is_i64(dt)) {
                        db_u8(code, 0xB8u); db_u32(code, (uint32_t)(in->imm_u64 & 0xFFFFFFFFu));
                        db_u8(code, 0xBAu); db_u32(code, (uint32_t)(in->imm_u64 >> 32));
                        x32_emit_store_slot64(code, sd);
                    } else {
                        uint8_t pr = x32_phys_reg(x32_rget(&ra, in->dst));
                        uint32_t iv = (uint32_t)(in->imm_u64 & 0xFFFFFFFFu);
                        if (pr != 0xFFu) { db_u8(code, (uint8_t)(0xB8u + pr)); db_u32(code, iv); }
                        else { db_u8(code, 0xB8u); db_u32(code, iv); x32_emit_store_slot(code, sd); }
                    }
                    break;
                case IR_CONST_FLOAT:
                    db_u8(code, 0xB8u); db_u32(code, (uint32_t)(in->imm_u64 & 0xFFFFFFFFu));
                    if (x32_is_f64(dt)) {
                        db_u8(code, 0xBAu); db_u32(code, (uint32_t)(in->imm_u64 >> 32));
                        x32_emit_store_slot64(code, sd);
                    } else {
                        x32_emit_store_slot(code, sd);
                    }
                    break;
                case IR_CONST_STR: {
                    uint32_t slen = (in->str_id < mod->string_count) ? (uint32_t)mod->strings[in->str_id].data.len : 0u;
                    db_u8(code, 0xB8u); x32_fix_push(fl, X32F_ABS_STR, code->len, fi, in->str_id); db_u32(code, 0);
                    db_u8(code, 0xBAu); db_u32(code, slen);
                    x32_emit_store_slot64(code, sd);
                    break;
                }
                case IR_ZERO_MEM:
                    db_bytes(code, "\x57\x8D\xBD", 3); db_u32(code, (uint32_t)sd);
                    db_u8(code, 0xB9u); db_u32(code, (uint32_t)in->imm_u64);
                    db_bytes(code, "\x31\xC0\xF3\xAA\x5F", 5);
                    break;
                case IR_COPY: {
                    uint32_t sz = x32_size(dt);
                    if (x32_is_agg(dt)) {
                        db_bytes(code, "\x56\x57\x8D\xB5", 4); db_u32(code, (uint32_t)sa);
                        db_bytes(code, "\x8D\xBD", 2); db_u32(code, (uint32_t)sd);
                        db_u8(code, 0xB9u); db_u32(code, sz);
                        db_bytes(code, "\xF3\xA4\x5F\x5E", 4);
                    } else if (sz == 8u) {
                        x32_emit_load_slot64(code, sa); x32_emit_store_slot64(code, sd);
                    } else {
                        x32_ld32(code, &ra, in->a, sa); x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_ADDR_OF:
                    db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)sa);
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                case IR_FIELD_PTR:
                    x32_ld32(code, &ra, in->a, sa);
                    if (in->imm_u64 != 0) { db_u8(code, 0x05u); db_u32(code, (uint32_t)in->imm_u64); }
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                case IR_INDEX_PTR:
                    x32_ld32(code, &ra, in->b, sb);
                    db_bytes(code, "\x69\xC0", 2); db_u32(code, (uint32_t)in->imm_u64);
                    {
                        uint8_t pr = x32_phys_reg(x32_rget(&ra, in->a));
                        if (pr != 0xFFu) { db_u8(code, 0x01u); db_u8(code, (uint8_t)(0xC0u | (pr << 3))); }
                        else { db_bytes(code, "\x03\x85", 2); db_u32(code, (uint32_t)sa); }
                    }
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                case IR_STR_PTR:
                    x32_emit_load_slot(code, sa);
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                case IR_STR_LEN:
                    x32_emit_load_slot(code, sa + 4);
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                case IR_FENCE:
                    db_bytes(code, "\x0F\xAE\xF0", 3); /* mfence */
                    break;
                case IR_TRAP:
                    db_bytes(code, "\x0F\x0B", 2); /* ud2 */
                    break;
                case IR_SIMD_DOT_F32:
                case IR_SIMD_DOT_F64:
                case IR_SIMD_BLEND_PREMUL:
                    db_bytes(code, "\x0F\x0B", 2); /* guarded in std.simd/std.image to x86_64/aarch64 */
                    break;
                case IR_ATOMIC_LOAD: {
                    const Type *lt = in->src_type ? in->src_type : dt;
                    x32_ld32(code, &ra, in->a, sa);
                    if (x32_is_i64(lt)) {
                        db_bytes(code, "\x56\x53\x89\xC6\x31\xC0\x31\xD2\x31\xDB\x31\xC9\xF0\x0F\xC7\x0E\x5B\x5E", 18);
                        x32_emit_store_slot64(code, sd);
                    } else {
                        db_bytes(code, "\x8B\x00", 2);
                        x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_ATOMIC_STORE: {
                    const Type *vt = in->src_type ? in->src_type : fn->slots[in->b].type;
                    if (x32_is_i64(vt)) {
                        db_bytes(code, "\x53\x56\x57", 3);
                        x32_ld32(code, &ra, in->a, sa); db_bytes(code, "\x89\xC7", 2); /* edi = ptr */
                        x32_emit_load_slot64(code, sb); db_bytes(code, "\x89\xC3\x89\xD1", 4); /* ecx:ebx = val */
                        db_bytes(code, "\x8B\x07\x8B\x57\x04", 5);
                        db_bytes(code, "\xF0\x0F\xC7\x0F\x75\xFA", 6); /* retry until stored */
                        db_bytes(code, "\x5F\x5E\x5B", 3);
                    } else {
                        x32_ld32(code, &ra, in->a, sa); db_bytes(code, "\x89\xC1", 2);
                        x32_ld32(code, &ra, in->b, sb); db_bytes(code, "\x87\x01", 2);
                    }
                    break;
                }
                case IR_ATOMIC_FAA: {
                    const Type *vt = in->src_type ? in->src_type : dt;
                    if (x32_is_i64(vt)) {
                        db_bytes(code, "\x53\x56\x57", 3);
                        x32_ld32(code, &ra, in->a, sa); db_bytes(code, "\x89\xC7", 2); /* edi = ptr */
                        x32_emit_load_slot64(code, sb); db_bytes(code, "\x50\x52", 2); /* [esp]=d_hi, [esp+4]=d_lo */
                        db_bytes(code, "\x8B\x07\x8B\x57\x04", 5); /* edx:eax = old */
                        db_bytes(code, "\x8B\x5C\x24\x04\x8B\x0C\x24\x01\xC3\x11\xD1", 11); /* ecx:ebx = old + delta */
                        db_bytes(code, "\xF0\x0F\xC7\x0F\x75\xEF", 6); /* lock cmpxchg8b [edi]; jne -17 */
                        db_bytes(code, "\x83\xC4\x08\x5F\x5E\x5B", 6);
                        x32_emit_store_slot64(code, sd);
                    } else {
                        x32_ld32(code, &ra, in->a, sa); db_bytes(code, "\x89\xC1", 2);
                        x32_ld32(code, &ra, in->b, sb); db_bytes(code, "\xF0\x0F\xC1\x01", 4);
                        x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_ATOMIC_CAS: {
                    const Type *vt = in->src_type ? in->src_type : dt;
                    int32_t sdes = soff[in->args[0]];
                    if (x32_is_i64(vt)) {
                        db_bytes(code, "\x53\x56\x57", 3);
                        x32_ld32(code, &ra, in->a, sa); db_bytes(code, "\x89\xC7", 2); /* edi = ptr */
                        x32_emit_load_slot64(code, sdes); db_bytes(code, "\x52\x50", 2); /* push des_hi, des_lo */
                        x32_emit_load_slot64(code, sb); /* edx:eax = expected */
                        db_bytes(code, "\x5B\x59", 2); /* pop ebx=des_lo, ecx=des_hi */
                        db_bytes(code, "\xF0\x0F\xC7\x0F", 4); /* lock cmpxchg8b [edi] */
                        db_bytes(code, "\x5F\x5E\x5B", 3);
                        x32_emit_store_slot64(code, sd);
                    } else {
                        x32_ld32(code, &ra, in->a, sa); db_bytes(code, "\x50", 1); /* push ptr */
                        x32_ld32(code, &ra, in->args[0], sdes); db_bytes(code, "\x89\xC1", 2); /* ecx = desired */
                        x32_ld32(code, &ra, in->b, sb); /* eax = expected */
                        db_bytes(code, "\x5A\xF0\x0F\xB1\x0A", 5); /* pop edx; lock cmpxchg [edx], ecx */
                        x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_LOAD: {
                    const Type *lt = dt ? dt : in->src_type;
                    uint32_t sz = x32_size(lt);
                    x32_ld32(code, &ra, in->a, sa);
                    db_bytes(code, "\x89\xC1", 2); /* ecx = ptr */
                    if (x32_is_agg(lt)) {
                        db_bytes(code, "\x56\x57\x89\xCE", 4);
                        db_bytes(code, "\x8D\xBD", 2); db_u32(code, (uint32_t)sd);
                        db_u8(code, 0xB9u); db_u32(code, sz);
                        db_bytes(code, "\xF3\xA4\x5F\x5E", 4);
                    } else if (sz == 1u) {
                        db_bytes(code, (lt && lt->is_signed) ? "\x0F\xBE\x01" : "\x0F\xB6\x01", 3);
                        x32_st32(code, &ra, in->dst, sd);
                    } else if (sz == 2u) {
                        db_bytes(code, (lt && lt->is_signed) ? "\x0F\xBF\x01" : "\x0F\xB7\x01", 3);
                        x32_st32(code, &ra, in->dst, sd);
                    } else if (sz == 8u) {
                        db_bytes(code, "\x8B\x01\x8B\x51\x04", 5);
                        x32_emit_store_slot64(code, sd);
                    } else {
                        db_bytes(code, "\x8B\x01", 2);
                        x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_STORE: {
                    const Type *vt = in->src_type ? in->src_type : fn->slots[in->b].type;
                    uint32_t sz = x32_size(vt);
                    x32_ld32(code, &ra, in->a, sa);
                    db_bytes(code, "\x89\xC1", 2); /* ecx = ptr */
                    if (x32_is_agg(vt)) {
                        db_bytes(code, "\x56\x57\x89\xCF", 4);
                        db_bytes(code, "\x8D\xB5", 2); db_u32(code, (uint32_t)sb);
                        db_u8(code, 0xB9u); db_u32(code, sz);
                        db_bytes(code, "\xF3\xA4\x5F\x5E", 4);
                    } else if (sz == 1u) {
                        x32_ld32(code, &ra, in->b, sb); db_bytes(code, "\x88\x01", 2);
                    } else if (sz == 2u) {
                        x32_ld32(code, &ra, in->b, sb); db_bytes(code, "\x66\x89\x01", 3);
                    } else if (sz == 8u) {
                        x32_emit_load_slot64(code, sb); db_bytes(code, "\x89\x01\x89\x51\x04", 5);
                    } else {
                        x32_ld32(code, &ra, in->b, sb); db_bytes(code, "\x89\x01", 2);
                    }
                    break;
                }
                case IR_CAST: {
                    const Type *at = fn->slots[in->a].type;
                    bool dst64 = x32_is_i64(dt);
                    bool src64 = x32_is_i64(at);
                    if (src64 && dst64) {
                        x32_emit_load_slot64(code, sa); x32_emit_store_slot64(code, sd);
                    } else if (!src64 && dst64) {
                        x32_ld32(code, &ra, in->a, sa);
                        uint32_t ssz = x32_size(at);
                        if (ssz == 1u) db_bytes(code, (at && at->is_signed) ? "\x0F\xBE\xC0" : "\x0F\xB6\xC0", 3);
                        else if (ssz == 2u) db_bytes(code, (at && at->is_signed) ? "\x0F\xBF\xC0" : "\x0F\xB7\xC0", 3);
                        if (at && at->is_signed) db_u8(code, 0x99u); /* cdq */
                        else db_bytes(code, "\x31\xD2", 2);
                        x32_emit_store_slot64(code, sd);
                    } else {
                        x32_ld32(code, &ra, in->a, sa);
                        uint32_t dsz = x32_size(dt);
                        if (dt && dt->kind == TY_BOOL) db_bytes(code, "\x85\xC0\x0F\x95\xC0\x0F\xB6\xC0", 8);
                        else if (dsz == 1u) db_bytes(code, dt->is_signed ? "\x0F\xBE\xC0" : "\x0F\xB6\xC0", 3);
                        else if (dsz == 2u) db_bytes(code, dt->is_signed ? "\x0F\xBF\xC0" : "\x0F\xB7\xC0", 3);
                        x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_ADD: case IR_SUB: case IR_MUL: case IR_DIV: case IR_MOD:
                case IR_AND: case IR_OR:  case IR_XOR: case IR_SHL: case IR_SHR: {
                    bool is64 = x32_is_i64(dt);
                    bool sg = in->src_type ? in->src_type->is_signed : (dt && dt->is_signed);
                    if (is64) {
                        if (in->op == IR_DIV || in->op == IR_MOD) {
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)(sb + 4));
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)sb);
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)(sa + 4));
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)sa);
                            x32_call_h(code, fl, (in->op == IR_DIV) ? (sg ? X32H_DIV_I64 : X32H_DIV_U64) : (sg ? X32H_MOD_I64 : X32H_MOD_U64));
                            db_bytes(code, "\x83\xC4\x10", 3);
                        } else if (in->op == IR_SHL || in->op == IR_SHR) {
                            x32_emit_load_slot64(code, sa);
                            x32_ld_ecx32(code, &ra, in->b, sb);
                            x32_call_h(code, fl, (in->op == IR_SHL) ? X32H_SHL64 : (sg ? X32H_SAR64 : X32H_SHR64));
                        } else if (in->op == IR_MUL) {
                            /* 64x64->64: alo*blo + ((alo*bhi + ahi*blo) << 32) */
                            db_bytes(code, "\x53\x56", 2);
                            db_bytes(code, "\x8B\x85", 2); db_u32(code, (uint32_t)sa);
                            db_bytes(code, "\xF7\xA5", 2); db_u32(code, (uint32_t)sb);
                            db_bytes(code, "\x89\xD3\x89\xC6", 4);
                            db_bytes(code, "\x8B\x85", 2); db_u32(code, (uint32_t)sa);
                            db_bytes(code, "\x0F\xAF\x85", 3); db_u32(code, (uint32_t)(sb + 4));
                            db_bytes(code, "\x01\xC3", 2);
                            db_bytes(code, "\x8B\x85", 2); db_u32(code, (uint32_t)(sa + 4));
                            db_bytes(code, "\x0F\xAF\x85", 3); db_u32(code, (uint32_t)sb);
                            db_bytes(code, "\x01\xC3\x89\xDA\x89\xF0", 6);
                            db_bytes(code, "\x5E\x5B", 2);
                        } else {
                            x32_emit_load_slot64(code, sa);
                            if (in->op == IR_ADD) { db_bytes(code, "\x03\x85", 2); db_u32(code, (uint32_t)sb); db_bytes(code, "\x13\x95", 2); db_u32(code, (uint32_t)(sb + 4)); }
                            else if (in->op == IR_SUB) { db_bytes(code, "\x2B\x85", 2); db_u32(code, (uint32_t)sb); db_bytes(code, "\x1B\x95", 2); db_u32(code, (uint32_t)(sb + 4)); }
                            else if (in->op == IR_AND) { db_bytes(code, "\x23\x85", 2); db_u32(code, (uint32_t)sb); db_bytes(code, "\x23\x95", 2); db_u32(code, (uint32_t)(sb + 4)); }
                            else if (in->op == IR_OR)  { db_bytes(code, "\x0B\x85", 2); db_u32(code, (uint32_t)sb); db_bytes(code, "\x0B\x95", 2); db_u32(code, (uint32_t)(sb + 4)); }
                            else                       { db_bytes(code, "\x33\x85", 2); db_u32(code, (uint32_t)sb); db_bytes(code, "\x33\x95", 2); db_u32(code, (uint32_t)(sb + 4)); }
                        }
                        x32_emit_store_slot64(code, sd);
                    } else {
                        x32_ld32(code, &ra, in->a, sa);
                        x32_ld_ecx32(code, &ra, in->b, sb);
                        if (in->op == IR_ADD)      db_bytes(code, "\x01\xC8", 2);
                        else if (in->op == IR_SUB) db_bytes(code, "\x29\xC8", 2);
                        else if (in->op == IR_MUL) db_bytes(code, "\x0F\xAF\xC1", 3);
                        else if (in->op == IR_AND) db_bytes(code, "\x21\xC8", 2);
                        else if (in->op == IR_OR)  db_bytes(code, "\x09\xC8", 2);
                        else if (in->op == IR_XOR) db_bytes(code, "\x31\xC8", 2);
                        else if (in->op == IR_SHL) db_bytes(code, "\xD3\xE0", 2);
                        else if (in->op == IR_SHR) db_bytes(code, sg ? "\xD3\xF8" : "\xD3\xE8", 2);
                        else {
                            if (sg) db_bytes(code, "\x99\xF7\xF9", 3);
                            else    db_bytes(code, "\x31\xD2\xF7\xF1", 4);
                            if (in->op == IR_MOD) db_bytes(code, "\x89\xD0", 2);
                        }
                        x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_NEG:
                    if (x32_is_i64(dt)) {
                        x32_emit_load_slot64(code, sa);
                        db_bytes(code, "\xF7\xD8\xF7\xD2\x83\xC0\x01\x83\xD2\x00", 10);
                        x32_emit_store_slot64(code, sd);
                    } else {
                        x32_ld32(code, &ra, in->a, sa); db_bytes(code, "\xF7\xD8", 2); x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                case IR_NOT:
                    x32_ld32(code, &ra, in->a, sa);
                    if (dt && dt->kind == TY_BOOL) db_bytes(code, "\x83\xF0\x01", 3);
                    else db_bytes(code, "\xF7\xD0", 2);
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: {
                    bool is64 = x32_is_f64(dt);
                    db_bytes(code, is64 ? "\xF2\x0F\x10\x85" : "\xF3\x0F\x10\x85", 4); db_u32(code, (uint32_t)sa);
                    db_bytes(code, is64 ? "\xF2\x0F\x10\x8D" : "\xF3\x0F\x10\x8D", 4); db_u32(code, (uint32_t)sb);
                    uint8_t opb = (in->op == IR_FADD) ? 0x58u : ((in->op == IR_FSUB) ? 0x5Cu : ((in->op == IR_FMUL) ? 0x59u : 0x5Eu));
                    db_u8(code, is64 ? 0xF2u : 0xF3u); db_u8(code, 0x0Fu); db_u8(code, opb); db_u8(code, 0xC1u);
                    db_bytes(code, is64 ? "\xF2\x0F\x11\x85" : "\xF3\x0F\x11\x85", 4); db_u32(code, (uint32_t)sd);
                    break;
                }
                case IR_FNEG: {
                    bool is64 = x32_is_f64(dt);
                    db_bytes(code, "\x0F\x57\xC0", 3);
                    db_bytes(code, is64 ? "\xF2\x0F\x10\x8D" : "\xF3\x0F\x10\x8D", 4); db_u32(code, (uint32_t)sa);
                    db_u8(code, is64 ? 0xF2u : 0xF3u); db_bytes(code, "\x0F\x5C\xC1", 3);
                    db_bytes(code, is64 ? "\xF2\x0F\x11\x85" : "\xF3\x0F\x11\x85", 4); db_u32(code, (uint32_t)sd);
                    break;
                }
                case IR_ITOF: {
                    const Type *at = fn->slots[in->a].type;
                    bool d64 = x32_is_f64(dt);
                    if (x32_is_i64(at)) {
                        db_bytes(code, "\xDF\xAD", 2); db_u32(code, (uint32_t)sa);
                        db_bytes(code, d64 ? "\xDD\x9D" : "\xD9\x9D", 2); db_u32(code, (uint32_t)sd);
                    } else {
                        x32_ld32(code, &ra, in->a, sa);
                        if (at && !at->is_signed && at->kind == TY_U32) {
                            db_bytes(code, "\x31\xD2", 2); x32_emit_store_slot64(code, -24);
                            db_bytes(code, "\xDF\xAD", 2); db_u32(code, (uint32_t)-24);
                            db_bytes(code, d64 ? "\xDD\x9D" : "\xD9\x9D", 2); db_u32(code, (uint32_t)sd);
                        } else {
                            db_bytes(code, d64 ? "\xF2\x0F\x2A\xC0" : "\xF3\x0F\x2A\xC0", 4);
                            db_bytes(code, d64 ? "\xF2\x0F\x11\x85" : "\xF3\x0F\x11\x85", 4); db_u32(code, (uint32_t)sd);
                        }
                    }
                    break;
                }
                case IR_FTOI: {
                    const Type *at = fn->slots[in->a].type;
                    bool s64 = x32_is_f64(at);
                    if (x32_is_i64(dt)) {
                        db_bytes(code, s64 ? "\xDD\x85" : "\xD9\x85", 2); db_u32(code, (uint32_t)sa);
                        db_bytes(code, "\xD9\x7D\xEC\x66\x8B\x45\xEC\x66\x0D\x00\x0C\x66\x89\x45\xEA", 15);
                        db_bytes(code, "\xD9\x6D\xEA", 3);
                        db_bytes(code, "\xDF\xBD", 2); db_u32(code, (uint32_t)sd);
                        db_bytes(code, "\xD9\x6D\xEC", 3);
                    } else {
                        db_bytes(code, s64 ? "\xF2\x0F\x10\x85" : "\xF3\x0F\x10\x85", 4); db_u32(code, (uint32_t)sa);
                        db_bytes(code, s64 ? "\xF2\x0F\x2C\xC0" : "\xF3\x0F\x2C\xC0", 4);
                        x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_FCAST: {
                    bool d64 = x32_is_f64(dt);
                    bool s64 = x32_is_f64(fn->slots[in->a].type);
                    if (d64 && !s64) {
                        db_bytes(code, "\xF3\x0F\x10\x85", 4); db_u32(code, (uint32_t)sa);
                        db_bytes(code, "\xF3\x0F\x5A\xC0\xF2\x0F\x11\x85", 8); db_u32(code, (uint32_t)sd);
                    } else if (!d64 && s64) {
                        db_bytes(code, "\xF2\x0F\x10\x85", 4); db_u32(code, (uint32_t)sa);
                        db_bytes(code, "\xF2\x0F\x5A\xC0\xF3\x0F\x11\x85", 8); db_u32(code, (uint32_t)sd);
                    } else if (d64) {
                        x32_emit_load_slot64(code, sa); x32_emit_store_slot64(code, sd);
                    } else {
                        x32_emit_load_slot(code, sa); x32_emit_store_slot(code, sd);
                    }
                    break;
                }
                case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
                case IR_FCMP_LE: case IR_FCMP_GT: case IR_FCMP_GE: {
                    bool is64 = x32_is_f64(st);
                    bool swap = (in->op == IR_FCMP_LT || in->op == IR_FCMP_LE);
                    db_bytes(code, is64 ? "\xF2\x0F\x10\x85" : "\xF3\x0F\x10\x85", 4); db_u32(code, (uint32_t)(swap ? sb : sa));
                    db_bytes(code, is64 ? "\xF2\x0F\x10\x8D" : "\xF3\x0F\x10\x8D", 4); db_u32(code, (uint32_t)(swap ? sa : sb));
                    db_bytes(code, is64 ? "\x66\x0F\x2E\xC1" : "\x0F\x2E\xC1", is64 ? 4u : 3u);
                    if (in->op == IR_FCMP_EQ)      db_bytes(code, "\x0F\x94\xC0\x0F\x9B\xC4\x20\xE0\x0F\xB6\xC0", 11);
                    else if (in->op == IR_FCMP_NE) db_bytes(code, "\x0F\x95\xC0\x0F\x9A\xC4\x08\xE0\x0F\xB6\xC0", 11);
                    else if (in->op == IR_FCMP_GT || in->op == IR_FCMP_LT) db_bytes(code, "\x0F\x97\xC0\x0F\xB6\xC0", 6);
                    else db_bytes(code, "\x0F\x93\xC0\x0F\xB6\xC0", 6);
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                }
                case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
                case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                    bool sg = st && st->is_signed;
                    if (x32_is_i64(st)) {
                        x32_emit_load_slot64(code, sa); /* eax=alo, edx=ahi */
                        if (in->op == IR_CMP_EQ || in->op == IR_CMP_NE) {
                            db_bytes(code, "\x33\x85", 2); db_u32(code, (uint32_t)sb);
                            db_bytes(code, "\x33\x95", 2); db_u32(code, (uint32_t)(sb + 4));
                            db_bytes(code, "\x09\xD0", 2);
                            db_bytes(code, (in->op == IR_CMP_EQ) ? "\x0F\x94\xC0\x0F\xB6\xC0" : "\x0F\x95\xC0\x0F\xB6\xC0", 6);
                        } else {
                            db_bytes(code, "\x3B\x95", 2); db_u32(code, (uint32_t)(sb + 4)); /* cmp ahi, bhi */
                            size_t j_eq = code->len; db_bytes(code, "\x74\x00", 2);
                            uint8_t scc_h = (in->op == IR_CMP_LT || in->op == IR_CMP_LE) ? (sg ? 0x9Cu : 0x92u) : (sg ? 0x9Fu : 0x97u);
                            db_u8(code, 0x0Fu); db_u8(code, scc_h); db_u8(code, 0xC0u);
                            size_t j_done = code->len; db_bytes(code, "\xEB\x00", 2);
                            code->data[j_eq + 1u] = (uint8_t)(code->len - (j_eq + 2u));
                            db_bytes(code, "\x3B\x85", 2); db_u32(code, (uint32_t)sb); /* cmp alo, blo */
                            uint8_t scc_l = (in->op == IR_CMP_LT) ? 0x92u : ((in->op == IR_CMP_LE) ? 0x96u : ((in->op == IR_CMP_GT) ? 0x97u : 0x93u));
                            db_u8(code, 0x0Fu); db_u8(code, scc_l); db_u8(code, 0xC0u);
                            code->data[j_done + 1u] = (uint8_t)(code->len - (j_done + 2u));
                            db_bytes(code, "\x0F\xB6\xC0", 3);
                        }
                    } else {
                        x32_ld32(code, &ra, in->a, sa);
                        x32_cmp_eax32(code, &ra, in->b, sb);
                        uint8_t scc = 0x94u;
                        if (in->op == IR_CMP_NE)      scc = 0x95u;
                        else if (in->op == IR_CMP_LT) scc = sg ? 0x9Cu : 0x92u;
                        else if (in->op == IR_CMP_LE) scc = sg ? 0x9Eu : 0x96u;
                        else if (in->op == IR_CMP_GT) scc = sg ? 0x9Fu : 0x97u;
                        else if (in->op == IR_CMP_GE) scc = sg ? 0x9Du : 0x93u;
                        db_u8(code, 0x0Fu); db_u8(code, scc); db_bytes(code, "\xC0\x0F\xB6\xC0", 4);
                    }
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                }
                case IR_JMP:
                    db_u8(code, 0xE9u); x32_fix_push(fl, X32F_JMP_LABEL, code->len, fi, in->label_id); db_u32(code, 0);
                    break;
                case IR_JMP_IF:
                case IR_JMP_UNLESS:
                    x32_ld32(code, &ra, in->a, sa);
                    db_bytes(code, "\x85\xC0", 2);
                    db_u8(code, 0x0Fu); db_u8(code, (in->op == IR_JMP_IF) ? 0x85u : 0x84u);
                    x32_fix_push(fl, X32F_JMP_LABEL, code->len, fi, in->label_id); db_u32(code, 0);
                    break;
                case IR_LOAD_GLOBAL:
                    db_u8(code, 0xB9u); x32_fix_push(fl, X32F_ABS_GLOBAL, code->len, fi, in->sym_index); db_u32(code, 0);
                    if (x32_is_i64(dt) || x32_is_f64(dt)) { db_bytes(code, "\x8B\x01\x8B\x51\x04", 5); x32_emit_store_slot64(code, sd); }
                    else { db_bytes(code, "\x8B\x01", 2); x32_st32(code, &ra, in->dst, sd); }
                    break;
                case IR_STORE_GLOBAL:
                    db_u8(code, 0xB9u); x32_fix_push(fl, X32F_ABS_GLOBAL, code->len, fi, in->sym_index); db_u32(code, 0);
                    if (x32_is_i64(st) || x32_is_f64(st)) { x32_emit_load_slot64(code, sa); db_bytes(code, "\x89\x01\x89\x51\x04", 5); }
                    else { x32_ld32(code, &ra, in->a, sa); db_bytes(code, "\x89\x01", 2); }
                    break;
                case IR_ADDR_GLOBAL:
                    db_u8(code, 0xB8u); x32_fix_push(fl, X32F_ABS_GLOBAL, code->len, fi, in->sym_index); db_u32(code, 0);
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                case IR_ADDR_FN:
                    db_u8(code, 0xB8u); x32_fix_push(fl, X32F_ABS_FN, code->len, fi, in->sym_index); db_u32(code, 0);
                    x32_st32(code, &ra, in->dst, sd);
                    break;
                case IR_CALL_IND: {
                    uint32_t abytes = 0;
                    for (int32_t a = (int32_t)in->arg_count - 1; a >= 0; a--) {
                        int32_t as = in->args[a];
                        const Type *pt = fn->slots[as].type;
                        if (x32_is_i64(pt) || x32_is_f64(pt)) {
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)(soff[as] + 4));
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)soff[as]);
                            abytes += 8u;
                        } else {
                            x32_push32(code, &ra, as, soff[as]);
                            abytes += 4u;
                        }
                    }
                    x32_ld32(code, &ra, in->a, sa);
                    db_bytes(code, "\xFF\xD0", 2); /* call eax */
                    if (!is_win_stdcall && abytes > 0) { db_bytes(code, "\x81\xC4", 2); db_u32(code, abytes); }
                    if (in->dst >= 0) { x32_emit_store_slot64(code, sd); }
                    break;
                }
                case IR_CALL: {
                    const IrFunc *callee = &mod->funcs[in->sym_index];
                    bool csret = x32_is_agg(callee->ret_type);
                    uint32_t abytes = csret ? 4u : 0u;
                    for (int32_t a = (int32_t)in->arg_count - 1; a >= 0; a--) {
                        int32_t as = in->args[a];
                        const Type *pt = fn->slots[as].type;
                        if (x32_is_agg(pt)) {
                            db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)soff[as]);
                            db_u8(code, 0x50u); abytes += 4u;
                        } else if (x32_is_i64(pt) || x32_is_f64(pt)) {
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)(soff[as] + 4));
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)soff[as]);
                            abytes += 8u;
                        } else {
                            x32_push32(code, &ra, as, soff[as]);
                            abytes += 4u;
                        }
                    }
                    if (csret) { db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)sd); db_u8(code, 0x50u); }
                    db_u8(code, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, code->len, fi, in->sym_index); db_u32(code, 0);
                    if (abytes > 0) { db_bytes(code, "\x81\xC4", 2); db_u32(code, abytes); }
                    if (!csret && callee->ret_type && callee->ret_type->kind != TY_VOID && in->dst >= 0) {
                        if (x32_is_f64(callee->ret_type)) { db_bytes(code, "\xF2\x0F\x11\x85", 4); db_u32(code, (uint32_t)sd); }
                        else if (x32_is_f32(callee->ret_type)) { db_bytes(code, "\xF3\x0F\x11\x85", 4); db_u32(code, (uint32_t)sd); }
                        else if (x32_is_i64(callee->ret_type)) x32_emit_store_slot64(code, sd);
                        else x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_EXTERN_CALL: {
                    const IrExtern *ext = &mod->externs[in->sym_index];
                    uint32_t abytes = 0;
                    for (int32_t a = (int32_t)in->arg_count - 1; a >= 0; a--) {
                        int32_t as = in->args[a];
                        const Type *pt = ((uint32_t)a < ext->param_count) ? ext->param_types[a] : fn->slots[as].type;
                        if (x32_is_agg(pt)) {
                            db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)soff[as]);
                            db_u8(code, 0x50u); abytes += 4u;
                        } else if (x32_is_i64(pt) || x32_is_f64(pt)) {
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)(soff[as] + 4));
                            db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)soff[as]);
                            abytes += 8u;
                        } else {
                            x32_push32(code, &ra, as, soff[as]);
                            abytes += 4u;
                        }
                    }
                    if (is_win_stdcall) {
                        db_bytes(code, "\xFF\x15", 2);
                        x32_fix_push(fl, X32F_CALL_EXT, code->len, fi, in->sym_index);
                        db_u32(code, 0);
                    } else {
                        db_u8(code, 0xE8u);
                        x32_fix_push(fl, X32F_CALL_EXT, code->len, fi, in->sym_index);
                        db_u32(code, 0);
                        if (abytes > 0) { db_bytes(code, "\x81\xC4", 2); db_u32(code, abytes); }
                    }
                    if (ext->ret_type && ext->ret_type->kind != TY_VOID && in->dst >= 0) {
                        if (x32_is_i64(ext->ret_type)) x32_emit_store_slot64(code, sd);
                        else x32_st32(code, &ra, in->dst, sd);
                    }
                    break;
                }
                case IR_RET:
                    if (ret_agg && in->a >= 0) {
                        db_bytes(code, "\x8D\xB5", 2); db_u32(code, (uint32_t)sa);
                        db_bytes(code, "\x8B\x7D\x08", 3);
                        db_u8(code, 0xB9u); db_u32(code, x32_size(fn->ret_type));
                        db_bytes(code, "\xF3\xA4\x8B\x45\x08", 5);
                    } else if (fn->ret_type && fn->ret_type->kind != TY_VOID && in->a >= 0) {
                        if (x32_is_f64(fn->ret_type)) { db_bytes(code, "\xF2\x0F\x10\x85", 4); db_u32(code, (uint32_t)sa); }
                        else if (x32_is_f32(fn->ret_type)) { db_bytes(code, "\xF3\x0F\x10\x85", 4); db_u32(code, (uint32_t)sa); }
                        else if (x32_is_i64(fn->ret_type)) x32_emit_load_slot64(code, sa);
                        else x32_ld32(code, &ra, in->a, sa);
                    }
                    db_bytes(code, "\x8D\x65\xF4\x5F\x5E\x5B\x5D\xC3", 8);
                    break;
                case IR_FMT_BEGIN:
                    db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)sd); db_u8(code, 0x50u);
                    x32_call_h(code, fl, X32H_FMT_BEGIN);
                    db_bytes(code, "\x83\xC4\x04", 3);
                    break;
                case IR_FMT_APPEND_STR:
                    db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)sa); db_u8(code, 0x50u);
                    db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)sd); db_u8(code, 0x50u);
                    x32_call_h(code, fl, X32H_FMT_STR);
                    db_bytes(code, "\x83\xC4\x08", 3);
                    break;
                case IR_FMT_APPEND_INT: {
                    const Type *at = in->src_type ? in->src_type : fn->slots[in->a].type;
                    db_u8(code, 0x6Au); db_u8(code, (at && at->kind == TY_BOOL) ? 1u : 0u);
                    db_u8(code, 0x6Au); db_u8(code, (at && at->is_signed) ? 1u : 0u);
                    if (x32_is_i64(at)) {
                        db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)(sa + 4));
                        db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)sa);
                    } else {
                        x32_ld32(code, &ra, in->a, sa);
                        if (at && at->is_signed) db_u8(code, 0x99u); else db_bytes(code, "\x31\xD2", 2);
                        db_bytes(code, "\x52\x50", 2);
                    }
                    db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)sd); db_u8(code, 0x50u);
                    x32_call_h(code, fl, X32H_FMT_INT);
                    db_bytes(code, "\x83\xC4\x14", 3);
                    break;
                }
                case IR_FMT_FINISH:
                    db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)sd); db_u8(code, 0x50u);
                    x32_call_h(code, fl, X32H_FMT_FIN);
                    db_bytes(code, "\x83\xC4\x04", 3);
                    break;
                case IR_UI_SET_TEXT:
                    db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)(sa + 4));
                    db_bytes(code, "\xFF\xB5", 2); db_u32(code, (uint32_t)sa);
                    db_u8(code, 0x68u); db_u32(code, (uint32_t)in->imm_u64);
                    x32_call_h(code, fl, X32H_UI_SET_TEXT);
                    db_bytes(code, "\x83\xC4\x0C", 3);
                    break;
                case IR_UI_GET_TEXT:
                    db_u8(code, 0x68u); db_u32(code, (uint32_t)in->imm_u64);
                    db_bytes(code, "\x8D\x85", 2); db_u32(code, (uint32_t)sd); db_u8(code, 0x50u);
                    x32_call_h(code, fl, X32H_UI_GET_TEXT);
                    db_bytes(code, "\x83\xC4\x08", 3);
                    break;
                case IR_UI_SET_VALUE:
                    x32_push32(code, &ra, in->a, sa);
                    db_u8(code, 0x68u); db_u32(code, (uint32_t)in->imm_u64);
                    x32_call_h(code, fl, X32H_UI_SET_VALUE);
                    db_bytes(code, "\x83\xC4\x08", 3);
                    break;
                case IR_UI_GET_VALUE:
                    db_u8(code, 0x68u); db_u32(code, (uint32_t)in->imm_u64);
                    x32_call_h(code, fl, X32H_UI_GET_VALUE);
                    db_bytes(code, "\x83\xC4\x04", 3);
                    x32_emit_store_slot64(code, sd);
                    break;
                case IR_UI_MARK_DIRTY:
                    db_u8(code, 0x68u); db_u32(code, (uint32_t)in->imm_u64);
                    x32_call_h(code, fl, X32H_UI_MARK_DIRTY);
                    db_bytes(code, "\x83\xC4\x04", 3);
                    break;
                default:
                    break;
            }
        }
        /* Epilogue fallback */
        db_bytes(code, "\x31\xC0\x31\xD2\x8D\x65\xF4\x5F\x5E\x5B\x5D\xC3", 12);
        regalloc_destroy(&ra);
        free(soff);
    }
    return true;
}
