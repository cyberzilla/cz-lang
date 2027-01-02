#include "direct_internal.h"

/*
 * Direct WebAssembly (wasm32) binary emitter straight from Cz-lang IR.
 * Produces compact, fast standalone .wasm modules (magic "\0asm", version 1) with:
 *   - Exported linear memory ("memory", 1 page = 64 KiB)
 *   - Exported stack pointer / heap bump (__heap_base, __cz_alloc, __cz_heap_reset)
 *   - Root-only exports when mod->export_roots_only is set (pairs with ir_shake_unused)
 *   - Run-length grouped local declarations & inline constant folding/propagation
 *   - Power-of-2 strength reduction, immediate IR_INDEX_PTR shifts & i64 memcpy
 *   - Basic-block local.set/local.get -> local.tee peephole
 *   - Loop-aware structured Stackifier (native loop/block/br/br_if) with safe
 *     br_table state-machine fallback for irreducible CFGs.
 */

static void w_uleb(DirectBin *b, uint64_t v) {
    do {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if (v != 0) byte |= 0x80u;
        db_u8(b, byte);
    } while (v != 0);
}

static void w_sleb(DirectBin *b, int64_t v) {
    for (;;) {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if ((v == 0 && (byte & 0x40u) == 0) || (v == -1 && (byte & 0x40u) != 0)) {
            db_u8(b, byte);
            break;
        }
        db_u8(b, (uint8_t)(byte | 0x80u));
    }
}

static void w_str(DirectBin *b, const char *s, size_t n) {
    w_uleb(b, n);
    if (n > 0) db_bytes(b, s, n);
}

static void w_section(DirectBin *out, uint8_t id, const DirectBin *sec) {
    if (sec->len == 0) return;
    db_u8(out, id);
    w_uleb(out, sec->len);
    db_bytes(out, sec->data, sec->len);
}

static uint8_t w_valtype(const Type *t) {
    if (!t || t->kind == TY_VOID) return 0x7Eu;
    if (t->kind == TY_F32) return 0x7Du;
    if (t->kind == TY_F64) return 0x7Cu;
    if (t->kind == TY_BOOL || t->kind == TY_I8 || t->kind == TY_U8 ||
        t->kind == TY_I16 || t->kind == TY_U16 || t->kind == TY_I32 ||
        t->kind == TY_U32 || t->kind == TY_ISIZE || t->kind == TY_USIZE ||
        t->kind == TY_PTR || t->kind == TY_TYPED_PTR ||
        t->kind == TY_STR || t->kind == TY_SLICE || t->kind == TY_ARRAY ||
        t->kind == TY_STRUCT || t->kind == TY_ENUM) {
        return 0x7Fu;
    }
    return 0x7Eu;
}

static uint32_t w_type_size(const Type *t) {
    if (!t) return 8u;
    if (t->kind == TY_PTR || t->kind == TY_TYPED_PTR ||
        t->kind == TY_ISIZE || t->kind == TY_USIZE) return 4u;
    if (t->kind == TY_STR || t->kind == TY_SLICE) return 8u;
    return t->size > 0 ? t->size : 1u;
}

static bool w_is_agg(const Type *t) {
    return t && (t->kind == TY_STRUCT || t->kind == TY_ARRAY || t->kind == TY_ENUM ||
                 t->kind == TY_STR || t->kind == TY_SLICE);
}

static bool w_is_pow2_u64(uint64_t v, uint32_t *out_shift) {
    if (v == 0u || (v & (v - 1u)) != 0u) return false;
    uint32_t s = 0u;
    while (v > 1u) { v >>= 1; s++; }
    *out_shift = s;
    return true;
}

enum { WCK_NONE = 0, WCK_INT = 1, WCK_FLOAT = 2, WCK_NULL = 3 };

typedef struct WasmFnCtx {
    DirectBin *b;
    const IrFunc *fn;
    const uint32_t *slot_mem;
    const uint8_t *const_kind;
    const uint64_t *const_val;
    uint32_t fp_local;
    /* Basic-block-local peephole: convert `local.set X; local.get X` -> `local.tee X`. */
    size_t last_set_off;
    size_t last_set_end;
    uint32_t last_set_local;
} WasmFnCtx;

static void w_peep_reset(WasmFnCtx *ctx) {
    ctx->last_set_end = SIZE_MAX;
}

static void w_local_get(DirectBin *b, uint32_t idx) { db_u8(b, 0x20u); w_uleb(b, idx); }
static void w_local_set(DirectBin *b, uint32_t idx) { db_u8(b, 0x21u); w_uleb(b, idx); }
static void w_i32_const(DirectBin *b, int32_t v)    { db_u8(b, 0x41u); w_sleb(b, v); }
static void w_i64_const(DirectBin *b, int64_t v)    { db_u8(b, 0x42u); w_sleb(b, v); }

static void w_ctx_local_get(WasmFnCtx *ctx, uint32_t idx) {
    if (ctx->last_set_end == ctx->b->len && ctx->last_set_local == idx &&
        ctx->last_set_off < ctx->b->len && ctx->b->data[ctx->last_set_off] == 0x21u) {
        ctx->b->data[ctx->last_set_off] = 0x22u; /* local.tee */
        ctx->last_set_end = SIZE_MAX;
        return;
    }
    w_local_get(ctx->b, idx);
    ctx->last_set_end = SIZE_MAX;
}

static void w_ctx_local_set(WasmFnCtx *ctx, uint32_t idx) {
    ctx->last_set_off = ctx->b->len;
    w_local_set(ctx->b, idx);
    ctx->last_set_end = ctx->b->len;
    ctx->last_set_local = idx;
}

static void w_emit_load(DirectBin *b, const Type *t, uint32_t offset) {
    uint32_t sz = w_type_size(t);
    if (t && t->kind == TY_F32)      { db_u8(b, 0x2Au); w_uleb(b, 2); w_uleb(b, offset); }
    else if (t && t->kind == TY_F64) { db_u8(b, 0x2Bu); w_uleb(b, 3); w_uleb(b, offset); }
    else if (sz == 1u) { db_u8(b, (t && t->is_signed) ? 0x2Cu : 0x2Du); w_uleb(b, 0); w_uleb(b, offset); }
    else if (sz == 2u) { db_u8(b, (t && t->is_signed) ? 0x2Eu : 0x2Fu); w_uleb(b, 1); w_uleb(b, offset); }
    else if (sz == 4u) { db_u8(b, 0x28u); w_uleb(b, 2); w_uleb(b, offset); }
    else               { db_u8(b, 0x29u); w_uleb(b, 3); w_uleb(b, offset); }
}

static void w_emit_store(DirectBin *b, const Type *t, uint32_t offset) {
    uint32_t sz = w_type_size(t);
    if (t && t->kind == TY_F32)      { db_u8(b, 0x38u); w_uleb(b, 2); w_uleb(b, offset); }
    else if (t && t->kind == TY_F64) { db_u8(b, 0x39u); w_uleb(b, 3); w_uleb(b, offset); }
    else if (sz == 1u) { db_u8(b, 0x3Au); w_uleb(b, 0); w_uleb(b, offset); }
    else if (sz == 2u) { db_u8(b, 0x3Bu); w_uleb(b, 1); w_uleb(b, offset); }
    else if (sz == 4u) { db_u8(b, 0x36u); w_uleb(b, 2); w_uleb(b, offset); }
    else               { db_u8(b, 0x37u); w_uleb(b, 3); w_uleb(b, offset); }
}

static void w_emit_slot_addr(DirectBin *b, uint32_t fp_local, uint32_t frame_off) {
    w_local_get(b, fp_local);
    if (frame_off > 0) {
        w_i32_const(b, (int32_t)frame_off);
        db_u8(b, 0x6Au);
    }
}

static void w_convert_val(DirectBin *b, uint8_t got, uint8_t want, const Type *t) {
    if (got == want) return;
    if (want == 0x7Eu && got == 0x7Fu) {
        db_u8(b, (t && t->is_signed) ? 0xACu : 0xADu);
    } else if (want == 0x7Fu && got == 0x7Eu) {
        db_u8(b, 0xA7u);
    }
}

static void w_emit_const_val(DirectBin *b, uint8_t ck, uint64_t val, uint8_t dvt) {
    if (ck == WCK_NULL) {
        w_i32_const(b, 0);
    } else if (ck == WCK_FLOAT) {
        if (dvt == 0x7Du) {
            uint32_t bits = (uint32_t)val;
            db_u8(b, 0x43u); db_bytes(b, &bits, 4);
        } else {
            db_u8(b, 0x44u); db_bytes(b, &val, 8);
        }
    } else {
        if (dvt == 0x7Eu) w_i64_const(b, (int64_t)val);
        else              w_i32_const(b, (int32_t)val);
    }
}

static void w_read_slot(WasmFnCtx *ctx, uint32_t slot, uint8_t want) {
    const Type *t = ctx->fn->slots[slot].type;
    uint8_t vt = w_valtype(t);
    if (ctx->const_kind[slot] != WCK_NONE) {
        w_peep_reset(ctx);
        w_emit_const_val(ctx->b, ctx->const_kind[slot], ctx->const_val[slot], vt);
        w_convert_val(ctx->b, vt, want, t);
        return;
    }
    if (!w_is_agg(t) && ctx->slot_mem[slot] != UINT32_MAX) {
        w_peep_reset(ctx);
        w_emit_slot_addr(ctx->b, ctx->fp_local, ctx->slot_mem[slot]);
        w_emit_load(ctx->b, t, 0);
    } else {
        w_ctx_local_get(ctx, slot);
    }
    w_convert_val(ctx->b, vt, want, t);
}

static void w_read_ptr_or_agg(WasmFnCtx *ctx, uint32_t slot) {
    const IrSlot *sl = &ctx->fn->slots[slot];
    if (w_is_agg(sl->type) && ctx->slot_mem[slot] != UINT32_MAX && !sl->is_param) {
        w_peep_reset(ctx);
        w_emit_slot_addr(ctx->b, ctx->fp_local, ctx->slot_mem[slot]);
    } else {
        w_read_slot(ctx, slot, 0x7Fu);
    }
}

static void w_write_slot(WasmFnCtx *ctx, uint32_t slot, uint8_t got) {
    const Type *t = ctx->fn->slots[slot].type;
    w_convert_val(ctx->b, got, w_valtype(t), t);
    if (!w_is_agg(t) && ctx->slot_mem[slot] != UINT32_MAX) {
        w_local_set(ctx->b, slot);
        w_emit_slot_addr(ctx->b, ctx->fp_local, ctx->slot_mem[slot]);
        w_local_get(ctx->b, slot);
        w_emit_store(ctx->b, t, 0);
        w_peep_reset(ctx);
    } else {
        w_ctx_local_set(ctx, slot);
    }
}

/* Copy `sz` bytes using align=0 i64 chunks (fast on all WASM engines, zero unaligned trap). */
static void w_emit_memcpy_const(DirectBin *b, uint32_t sz, uint32_t dst_local, uint32_t src_local, uint32_t idx_local) {
    if (sz == 0u) return;
    if (sz <= 32u) {
        uint32_t o = 0u;
        while (o + 8u <= sz) {
            w_local_get(b, dst_local);
            w_local_get(b, src_local);
            db_u8(b, 0x29u); w_uleb(b, 0); w_uleb(b, o); /* i64.load align=0 */
            db_u8(b, 0x37u); w_uleb(b, 0); w_uleb(b, o); /* i64.store align=0 */
            o += 8u;
        }
        while (o + 4u <= sz) {
            w_local_get(b, dst_local);
            w_local_get(b, src_local);
            db_u8(b, 0x28u); w_uleb(b, 0); w_uleb(b, o);
            db_u8(b, 0x36u); w_uleb(b, 0); w_uleb(b, o);
            o += 4u;
        }
        while (o < sz) {
            w_local_get(b, dst_local);
            w_local_get(b, src_local);
            db_u8(b, 0x2Du); w_uleb(b, 0); w_uleb(b, o);
            db_u8(b, 0x3Au); w_uleb(b, 0); w_uleb(b, o);
            o += 1u;
        }
        return;
    }
    uint32_t bulk = sz & ~7u;
    if (bulk > 0u) {
        w_i32_const(b, 0);
        w_local_set(b, idx_local);
        db_u8(b, 0x03u); db_u8(b, 0x40u);
        w_local_get(b, dst_local); w_local_get(b, idx_local); db_u8(b, 0x6Au);
        w_local_get(b, src_local); w_local_get(b, idx_local); db_u8(b, 0x6Au);
        db_u8(b, 0x29u); w_uleb(b, 0); w_uleb(b, 0);
        db_u8(b, 0x37u); w_uleb(b, 0); w_uleb(b, 0);
        w_local_get(b, idx_local); w_i32_const(b, 8); db_u8(b, 0x6Au);
        db_u8(b, 0x22u); w_uleb(b, idx_local);
        w_i32_const(b, (int32_t)bulk); db_u8(b, 0x49u);
        db_u8(b, 0x0Du); w_uleb(b, 0);
        db_u8(b, 0x0Bu);
    }
    uint32_t o = bulk;
    if (o + 4u <= sz) {
        w_local_get(b, dst_local);
        w_local_get(b, src_local);
        db_u8(b, 0x28u); w_uleb(b, 0); w_uleb(b, o);
        db_u8(b, 0x36u); w_uleb(b, 0); w_uleb(b, o);
        o += 4u;
    }
    for (; o < sz; o++) {
        w_local_get(b, dst_local);
        w_local_get(b, src_local);
        db_u8(b, 0x2Du); w_uleb(b, 0); w_uleb(b, o);
        db_u8(b, 0x3Au); w_uleb(b, 0); w_uleb(b, o);
    }
}

/* ----- Loop-aware structured Stackifier plan (with dry-run LIFO verifier) ----- */
typedef struct WasmScopeFrame {
    bool is_loop;
    uint32_t target;   /* loop header block (if is_loop) or forward target block (if !is_loop) */
    uint32_t end_pos;  /* exclusive block index where scope closes */
} WasmScopeFrame;

typedef struct WasmStackPlan {
    bool ok;
    uint32_t *loop_end;   /* UINT32_MAX if block b is not a loop header */
    uint32_t *open_at;    /* UINT32_MAX if block t needs no forward block */
} WasmStackPlan;

static bool w_plan_stackify(const IrFunc *fn, uint32_t blk_count, const uint32_t *lbl_to_blk, uint32_t max_lbl, WasmStackPlan *pl) {
    memset(pl, 0, sizeof(*pl));
    if (blk_count == 0u) return false;
    pl->loop_end = (uint32_t *)malloc(blk_count * sizeof(uint32_t));
    pl->open_at = (uint32_t *)malloc((blk_count + 1u) * sizeof(uint32_t));
    if (!pl->loop_end || !pl->open_at) { free(pl->loop_end); free(pl->open_at); pl->loop_end = NULL; pl->open_at = NULL; return false; }
    for (uint32_t b = 0; b < blk_count; b++) { pl->loop_end[b] = UINT32_MAX; pl->open_at[b] = UINT32_MAX; }
    pl->open_at[blk_count] = UINT32_MAX;

    /* Pass 1: find loop headers & forward block open points from IR jumps. */
    uint32_t cur_blk = 0;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *in = &fn->instrs[i];
        if (in->op == IR_LABEL) { cur_blk++; continue; }
        if (in->op != IR_JMP && in->op != IR_JMP_IF && in->op != IR_JMP_UNLESS) continue;
        uint32_t tb = (in->label_id < max_lbl) ? lbl_to_blk[in->label_id] : 0u;
        if (tb >= blk_count) return false;
        bool is_last = (i + 1u >= fn->instr_count || fn->instrs[i + 1u].op == IR_LABEL);
        if (tb <= cur_blk) {
            if (pl->loop_end[tb] == UINT32_MAX || cur_blk > pl->loop_end[tb]) pl->loop_end[tb] = cur_blk;
        } else if (tb > cur_blk + 1u || !is_last) {
            if (pl->open_at[tb] == UINT32_MAX || cur_blk < pl->open_at[tb]) pl->open_at[tb] = cur_blk;
        }
    }

    /* Pass 2: transitively expand enclosing loops & pull outward-escaping forward blocks outside loops. */
    bool changed = true;
    uint32_t guard = 0u;
    while (changed && guard++ < blk_count * 4u + 16u) {
        changed = false;
        for (uint32_t h1 = 0; h1 < blk_count; h1++) {
            if (pl->loop_end[h1] == UINT32_MAX) continue;
            for (uint32_t h2 = h1 + 1u; h2 <= pl->loop_end[h1]; h2++) {
                if (pl->loop_end[h2] != UINT32_MAX && pl->loop_end[h2] > pl->loop_end[h1]) {
                    pl->loop_end[h1] = pl->loop_end[h2];
                    changed = true;
                }
            }
        }
        for (uint32_t t = 0; t < blk_count; t++) {
            if (pl->open_at[t] == UINT32_MAX) continue;
            for (uint32_t h = 0; h < blk_count; h++) {
                if (pl->loop_end[h] == UINT32_MAX) continue;
                uint32_t e = pl->loop_end[h];
                if (pl->open_at[t] >= h && pl->open_at[t] <= e && t > e) {
                    if (pl->open_at[t] > h) { pl->open_at[t] = h; changed = true; }
                }
            }
        }
    }

    /* Pass 3: exact LIFO dry-run simulating open/close & every branch target. */
    uint32_t cap = blk_count * 2u + 8u;
    WasmScopeFrame *stk = (WasmScopeFrame *)malloc(cap * sizeof(WasmScopeFrame));
    WasmScopeFrame *opens = (WasmScopeFrame *)malloc(cap * sizeof(WasmScopeFrame));
    if (!stk || !opens) { free(stk); free(opens); return false; }
    uint32_t sp = 0;
    bool valid = true;
    uint32_t ii = 0;

    for (uint32_t b = 0; b < blk_count && valid; b++) {
        /* (a) Close forward blocks ending at b. */
        if (pl->open_at[b] != UINT32_MAX) {
            if (sp == 0 || stk[sp - 1u].is_loop || stk[sp - 1u].target != b) { valid = false; break; }
            sp--;
        }
        /* (b) Gather scopes opening at b and sort by end_pos desc (blocks outside loops on ties). */
        uint32_t oc = 0;
        for (uint32_t t = b + 1u; t < blk_count; t++) {
            if (pl->open_at[t] == b) {
                if (oc >= cap) { valid = false; break; }
                opens[oc++] = (WasmScopeFrame){ false, t, t };
            }
        }
        if (valid && pl->loop_end[b] != UINT32_MAX) {
            if (oc >= cap) valid = false;
            else opens[oc++] = (WasmScopeFrame){ true, b, pl->loop_end[b] + 1u };
        }
        if (!valid) break;
        for (uint32_t a = 0; a < oc; a++) {
            for (uint32_t c = a + 1u; c < oc; c++) {
                bool swap = (opens[c].end_pos > opens[a].end_pos) ||
                            (opens[c].end_pos == opens[a].end_pos && !opens[c].is_loop && opens[a].is_loop);
                if (swap) { WasmScopeFrame tmp = opens[a]; opens[a] = opens[c]; opens[c] = tmp; }
            }
        }
        for (uint32_t a = 0; a < oc; a++) {
            if (sp >= cap) { valid = false; break; }
            stk[sp++] = opens[a];
        }
        /* (c) Check every jump inside block b. */
        if (b > 0 && ii < fn->instr_count && fn->instrs[ii].op == IR_LABEL) ii++;
        while (ii < fn->instr_count && fn->instrs[ii].op != IR_LABEL) {
            const IrInstr *in = &fn->instrs[ii++];
            if (in->op != IR_JMP && in->op != IR_JMP_IF && in->op != IR_JMP_UNLESS) continue;
            uint32_t tb = (in->label_id < max_lbl) ? lbl_to_blk[in->label_id] : 0u;
            bool is_last = (ii >= fn->instr_count || fn->instrs[ii].op == IR_LABEL);
            if (tb == b + 1u && is_last) continue;
            bool want_loop = (tb <= b);
            bool found = false;
            for (int32_t k = (int32_t)sp - 1; k >= 0; k--) {
                if (stk[k].is_loop == want_loop && stk[k].target == tb) { found = true; break; }
            }
            if (!found) { valid = false; break; }
        }
        /* (d) Close loops ending at b (innermost first). */
        while (valid && sp > 0 && stk[sp - 1u].is_loop && stk[sp - 1u].end_pos == b + 1u) {
            sp--;
        }
    }
    if (valid && sp != 0) valid = false;

    free(stk); free(opens);
    pl->ok = valid;
    return valid;
}

static uint8_t w_builtin_opcode(const IrExtern *ext) {
    if (!ext || !str_eq_cstr(ext->lib_name, "cz.wasm")) return 0u;
    if (str_eq_cstr(ext->sym_name, "f64_abs"))     return 0x99u;
    if (str_eq_cstr(ext->sym_name, "f64_ceil"))    return 0x9Bu;
    if (str_eq_cstr(ext->sym_name, "f64_floor"))   return 0x9Cu;
    if (str_eq_cstr(ext->sym_name, "f64_trunc"))   return 0x9Du;
    if (str_eq_cstr(ext->sym_name, "f64_nearest")) return 0x9Eu;
    if (str_eq_cstr(ext->sym_name, "f64_sqrt"))    return 0x9Fu;
    if (str_eq_cstr(ext->sym_name, "f64_min"))     return 0xA4u;
    if (str_eq_cstr(ext->sym_name, "f64_max"))     return 0xA5u;
    if (str_eq_cstr(ext->sym_name, "f32_abs"))     return 0x8Bu;
    if (str_eq_cstr(ext->sym_name, "f32_ceil"))    return 0x8Du;
    if (str_eq_cstr(ext->sym_name, "f32_floor"))   return 0x8Eu;
    if (str_eq_cstr(ext->sym_name, "f32_sqrt"))    return 0x91u;
    if (str_eq_cstr(ext->sym_name, "f32_min"))     return 0x96u;
    if (str_eq_cstr(ext->sym_name, "f32_max"))     return 0x97u;
    if (str_eq_cstr(ext->sym_name, "f32_to_u32"))  return 0xBCu;
    if (str_eq_cstr(ext->sym_name, "u32_to_f32"))  return 0xBEu;
    if (str_eq_cstr(ext->sym_name, "f64_to_u64"))  return 0xBDu;
    if (str_eq_cstr(ext->sym_name, "u64_to_f64"))  return 0xBFu;
    return 0u;
}

typedef struct WasmRtInfo {
    bool has_fmt;
    bool has_czi;
    uint32_t fmt_pos_addr;
    uint32_t fmt_buf_addr;
    uint32_t fmt_tmp_addr;
    uint32_t rt_true_addr;
    uint32_t rt_false_addr;
    uint32_t ui_scratch_addr;
    uint32_t imp_ui_set_text;
    uint32_t imp_ui_get_text;
    uint32_t imp_ui_set_value;
    uint32_t imp_ui_get_value;
    uint32_t imp_ui_mark_dirty;
    uint32_t fn_fmt_begin;
    uint32_t fn_fmt_str;
    uint32_t fn_fmt_int;
} WasmRtInfo;

static bool w_emit_func_body(
    const IrModule *mod, uint32_t fi,
    const uint32_t *str_offs, const uint32_t *glob_offs,
    const uint32_t *ext_to_imp, uint32_t imp_count,
    const WasmRtInfo *rt,
    DirectBin *code_out, DiagList *diags
) {
    (void)diags;
    const IrFunc *fn = &mod->funcs[fi];
    uint32_t nslots = fn->slot_count;
    uint32_t pc_local = nslots;
    uint32_t fp_local = nslots + 1u;
    uint32_t tmp_local = nslots + 2u;
    uint32_t cpy_dst_local = nslots + 3u;
    uint32_t cpy_idx_local = nslots + 4u;

    /* Assign linear-memory frame offsets for aggregate/address-taken slots + track pure constant slots. */
    uint32_t *slot_mem = (uint32_t *)calloc(nslots ? nslots : 1u, sizeof(uint32_t));
    bool *need_mem = (bool *)calloc(nslots ? nslots : 1u, sizeof(bool));
    uint32_t *def_cnt = (uint32_t *)calloc(nslots ? nslots : 1u, sizeof(uint32_t));
    uint8_t *const_kind = (uint8_t *)calloc(nslots ? nslots : 1u, sizeof(uint8_t));
    uint64_t *const_val = (uint64_t *)calloc(nslots ? nslots : 1u, sizeof(uint64_t));
    uint32_t frame_sz = 0;

    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *in = &fn->instrs[i];
        if (in->op == IR_ADDR_OF && in->a >= 0 && (uint32_t)in->a < nslots) need_mem[in->a] = true;
        if (in->op == IR_ZERO_MEM && in->dst >= 0 && (uint32_t)in->dst < nslots) need_mem[in->dst] = true;
        if (in->op == IR_FIELD_PTR && in->a >= 0 && (uint32_t)in->a < nslots && w_is_agg(fn->slots[in->a].type)) need_mem[in->a] = true;
        if (in->dst >= 0 && (uint32_t)in->dst < nslots) def_cnt[in->dst]++;
    }
    for (uint32_t s = 0; s < nslots; s++) {
        if (need_mem[s] || w_is_agg(fn->slots[s].type)) {
            frame_sz = (uint32_t)align_up(frame_sz, 8u);
            slot_mem[s] = frame_sz;
            frame_sz += (uint32_t)align_up(w_type_size(fn->slots[s].type), 8u);
        } else {
            slot_mem[s] = UINT32_MAX;
        }
    }
    frame_sz = (uint32_t)align_up(frame_sz, 16u);

    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *in = &fn->instrs[i];
        if (in->dst < 0 || (uint32_t)in->dst >= nslots) continue;
        uint32_t s = (uint32_t)in->dst;
        if (def_cnt[s] != 1u || fn->slots[s].is_param || slot_mem[s] != UINT32_MAX) continue;
        if (in->op == IR_CONST_INT || in->op == IR_CONST_BOOL) {
            const_kind[s] = WCK_INT; const_val[s] = in->imm_u64;
        } else if (in->op == IR_CONST_FLOAT) {
            const_kind[s] = WCK_FLOAT; const_val[s] = in->imm_u64;
        } else if (in->op == IR_CONST_NULL) {
            const_kind[s] = WCK_NULL; const_val[s] = 0u;
        }
    }

    /* Count basic blocks split at IR_LABEL instructions. */
    uint32_t max_lbl = fn->label_count + 1u;
    uint32_t *lbl_to_blk = (uint32_t *)calloc(max_lbl, sizeof(uint32_t));
    uint32_t blk_count = 1u;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_LABEL) {
            uint32_t lid = fn->instrs[i].label_id;
            if (lid < max_lbl) lbl_to_blk[lid] = blk_count;
            blk_count++;
        }
    }

    WasmStackPlan plan;
    bool use_stack = w_plan_stackify(fn, blk_count, lbl_to_blk, max_lbl, &plan);

    DirectBin body; memset(&body, 0, sizeof(body));
    WasmFnCtx ctx = { &body, fn, slot_mem, const_kind, const_val, fp_local, 0, SIZE_MAX, 0 };

    /* Declare locals beyond params with run-length grouping by valtype. */
    DirectBin locals; memset(&locals, 0, sizeof(locals));
    uint8_t grp_types[64];
    uint32_t grp_counts[64];
    uint32_t grp_n = 0;
    DirectBin grp_buf; memset(&grp_buf, 0, sizeof(grp_buf));
    uint32_t cur_run = 0;
    uint8_t cur_vt = 0;
    for (uint32_t s = fn->param_count; s < nslots; s++) {
        uint8_t vt = w_valtype(fn->slots[s].type);
        if (cur_run > 0 && vt == cur_vt) {
            cur_run++;
        } else {
            if (cur_run > 0) { w_uleb(&grp_buf, cur_run); db_u8(&grp_buf, cur_vt); grp_n++; }
            cur_vt = vt; cur_run = 1u;
        }
    }
    if (cur_run > 0 && cur_vt == 0x7Fu) {
        cur_run += 5u;
        w_uleb(&grp_buf, cur_run); db_u8(&grp_buf, cur_vt); grp_n++;
    } else {
        if (cur_run > 0) { w_uleb(&grp_buf, cur_run); db_u8(&grp_buf, cur_vt); grp_n++; }
        w_uleb(&grp_buf, 5u); db_u8(&grp_buf, 0x7Fu); grp_n++;
    }
    (void)grp_types; (void)grp_counts;
    w_uleb(&locals, grp_n);
    db_bytes(&locals, grp_buf.data, grp_buf.len);
    direct_bin_destroy(&grp_buf);

    /* Prologue: allocate linear-memory frame only when frame_sz > 0. */
    if (frame_sz > 0) {
        db_u8(&body, 0x23u); w_uleb(&body, 0);
        w_local_set(&body, fp_local);
        w_local_get(&body, fp_local);
        w_i32_const(&body, (int32_t)frame_sz);
        db_u8(&body, 0x6Au);
        db_u8(&body, 0x24u); w_uleb(&body, 0);
        for (uint32_t p = 0; p < fn->param_count && p < nslots; p++) {
            const Type *pt = fn->slots[p].type;
            if (!w_is_agg(pt) && slot_mem[p] != UINT32_MAX) {
                w_emit_slot_addr(&body, fp_local, slot_mem[p]);
                w_local_get(&body, p);
                w_emit_store(&body, pt, 0);
            }
        }
    }

    bool ok = true;
    WasmScopeFrame *stk = NULL;
    WasmScopeFrame *opens = NULL;
    uint32_t sp = 0;
    uint32_t stk_cap = blk_count * 2u + 8u;
    uint32_t loop_depth_base = blk_count - 1u;

    if (use_stack) {
        stk = (WasmScopeFrame *)malloc(stk_cap * sizeof(WasmScopeFrame));
        opens = (WasmScopeFrame *)malloc(stk_cap * sizeof(WasmScopeFrame));
        if (!stk || !opens) { free(stk); free(opens); stk = NULL; opens = NULL; use_stack = false; }
    }
    if (!use_stack) {
        w_i32_const(&body, 0);
        w_local_set(&body, pc_local);
        db_u8(&body, 0x03u); db_u8(&body, 0x40u); /* loop $disp */
        for (uint32_t b = 0; b < blk_count; b++) { db_u8(&body, 0x02u); db_u8(&body, 0x40u); }
        w_local_get(&body, pc_local);
        db_u8(&body, 0x0Eu);
        w_uleb(&body, blk_count);
        for (uint32_t b = 0; b < blk_count; b++) w_uleb(&body, b);
        w_uleb(&body, 0);
        db_u8(&body, 0x0Bu);
    }

    uint32_t ii = 0;
    for (uint32_t cur_blk = 0; cur_blk < blk_count && ok; cur_blk++) {
        w_peep_reset(&ctx);
        if (use_stack) {
            if (plan.open_at[cur_blk] != UINT32_MAX) {
                db_u8(&body, 0x0Bu); /* end forward block */
                sp--;
            }
            uint32_t oc = 0;
            for (uint32_t t = cur_blk + 1u; t < blk_count; t++) {
                if (plan.open_at[t] == cur_blk) opens[oc++] = (WasmScopeFrame){ false, t, t };
            }
            if (plan.loop_end[cur_blk] != UINT32_MAX) {
                opens[oc++] = (WasmScopeFrame){ true, cur_blk, plan.loop_end[cur_blk] + 1u };
            }
            for (uint32_t a = 0; a < oc; a++) {
                for (uint32_t c = a + 1u; c < oc; c++) {
                    bool swap = (opens[c].end_pos > opens[a].end_pos) ||
                                (opens[c].end_pos == opens[a].end_pos && !opens[c].is_loop && opens[a].is_loop);
                    if (swap) { WasmScopeFrame tmp = opens[a]; opens[a] = opens[c]; opens[c] = tmp; }
                }
            }
            for (uint32_t a = 0; a < oc; a++) {
                db_u8(&body, opens[a].is_loop ? 0x03u : 0x02u);
                db_u8(&body, 0x40u);
                stk[sp++] = opens[a];
            }
        } else if (cur_blk > 0) {
            db_u8(&body, 0x0Bu);
        }

        if (cur_blk > 0 && ii < fn->instr_count && fn->instrs[ii].op == IR_LABEL) ii++;
        while (ii < fn->instr_count && fn->instrs[ii].op != IR_LABEL) {
            const IrInstr *in = &fn->instrs[ii++];
            const Type *dt = (in->dst >= 0 && (uint32_t)in->dst < nslots) ? fn->slots[in->dst].type : in->type;
            const Type *st = in->src_type ? in->src_type : ((in->a >= 0 && (uint32_t)in->a < nslots) ? fn->slots[in->a].type : in->type);
            uint8_t dvt = w_valtype(dt);
            uint8_t svt = w_valtype(st);

            /* Skip materialization of pure constant slots — inlined directly at every read site. */
            if ((in->op == IR_CONST_INT || in->op == IR_CONST_BOOL ||
                 in->op == IR_CONST_FLOAT || in->op == IR_CONST_NULL) &&
                in->dst >= 0 && const_kind[in->dst] != WCK_NONE) {
                continue;
            }

            switch (in->op) {
                case IR_NOP: break;
                case IR_CONST_INT:
                case IR_CONST_BOOL:
                    w_peep_reset(&ctx);
                    if (dvt == 0x7Eu) w_i64_const(&body, (int64_t)in->imm_u64);
                    else              w_i32_const(&body, (int32_t)in->imm_u64);
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                case IR_CONST_NULL:
                    w_peep_reset(&ctx);
                    w_i32_const(&body, 0);
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                case IR_CONST_FLOAT:
                    w_peep_reset(&ctx);
                    if (dvt == 0x7Du) {
                        uint32_t bits = (uint32_t)in->imm_u64;
                        db_u8(&body, 0x43u); db_bytes(&body, &bits, 4);
                    } else {
                        db_u8(&body, 0x44u); db_bytes(&body, &in->imm_u64, 8);
                    }
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                case IR_CONST_STR: {
                    w_peep_reset(&ctx);
                    uint32_t soff = (in->str_id < mod->string_count) ? str_offs[in->str_id] : 0u;
                    uint32_t slen = (in->str_id < mod->string_count) ? (uint32_t)mod->strings[in->str_id].data.len : 0u;
                    if (slot_mem[in->dst] != UINT32_MAX) {
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_i32_const(&body, (int32_t)soff);
                        db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 0);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_i32_const(&body, (int32_t)slen);
                        db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 4);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_ctx_local_set(&ctx, (uint32_t)in->dst);
                    } else {
                        w_i32_const(&body, (int32_t)soff);
                        w_ctx_local_set(&ctx, (uint32_t)in->dst);
                    }
                    break;
                }
                case IR_ZERO_MEM: {
                    w_peep_reset(&ctx);
                    if (slot_mem[in->dst] != UINT32_MAX) {
                        uint32_t n = (uint32_t)in->imm_u64;
                        if (n > 64u) {
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                            w_local_set(&body, cpy_dst_local);
                            uint32_t bulk = n & ~7u;
                            if (bulk > 0u) {
                                w_i32_const(&body, 0);
                                w_local_set(&body, cpy_idx_local);
                                db_u8(&body, 0x03u); db_u8(&body, 0x40u);
                                w_local_get(&body, cpy_dst_local); w_local_get(&body, cpy_idx_local); db_u8(&body, 0x6Au);
                                w_i64_const(&body, 0);
                                db_u8(&body, 0x37u); w_uleb(&body, 0); w_uleb(&body, 0);
                                w_local_get(&body, cpy_idx_local); w_i32_const(&body, 8); db_u8(&body, 0x6Au);
                                db_u8(&body, 0x22u); w_uleb(&body, cpy_idx_local);
                                w_i32_const(&body, (int32_t)bulk); db_u8(&body, 0x49u);
                                db_u8(&body, 0x0Du); w_uleb(&body, 0);
                                db_u8(&body, 0x0Bu);
                            }
                            uint32_t o = bulk;
                            if (o + 4u <= n) {
                                w_local_get(&body, cpy_dst_local);
                                w_i32_const(&body, 0);
                                db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, o);
                                o += 4u;
                            }
                            while (o < n) {
                                w_local_get(&body, cpy_dst_local);
                                w_i32_const(&body, 0);
                                db_u8(&body, 0x3Au); w_uleb(&body, 0); w_uleb(&body, o);
                                o += 1u;
                            }
                            w_local_get(&body, cpy_dst_local);
                            w_ctx_local_set(&ctx, (uint32_t)in->dst);
                            break;
                        }
                        uint32_t o = 0u;
                        while (o + 8u <= n) {
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst] + o);
                            w_i64_const(&body, 0);
                            db_u8(&body, 0x37u); w_uleb(&body, 0); w_uleb(&body, 0);
                            o += 8u;
                        }
                        while (o + 4u <= n) {
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst] + o);
                            w_i32_const(&body, 0);
                            db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 0);
                            o += 4u;
                        }
                        while (o < n) {
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst] + o);
                            w_i32_const(&body, 0);
                            db_u8(&body, 0x3Au); w_uleb(&body, 0); w_uleb(&body, 0);
                            o += 1u;
                        }
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_ctx_local_set(&ctx, (uint32_t)in->dst);
                    }
                    break;
                }
                case IR_COPY:
                    if (w_is_agg(dt) && slot_mem[in->dst] != UINT32_MAX &&
                        (slot_mem[in->a] != UINT32_MAX || fn->slots[in->a].is_param)) {
                        w_peep_reset(&ctx);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_local_set(&body, cpy_dst_local);
                        w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                        w_local_set(&body, tmp_local);
                        w_emit_memcpy_const(&body, w_type_size(dt), cpy_dst_local, tmp_local, cpy_idx_local);
                        w_local_get(&body, cpy_dst_local);
                        w_ctx_local_set(&ctx, (uint32_t)in->dst);
                    } else {
                        w_read_slot(&ctx, (uint32_t)in->a, dvt);
                        w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    }
                    break;
                case IR_ADDR_OF: {
                    w_peep_reset(&ctx);
                    const IrSlot *sl = &fn->slots[in->a];
                    if (w_is_agg(sl->type) && sl->is_param) w_local_get(&body, (uint32_t)in->a);
                    else if (slot_mem[in->a] != UINT32_MAX) w_emit_slot_addr(&body, fp_local, slot_mem[in->a]);
                    else w_i32_const(&body, 0);
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                }
                case IR_FIELD_PTR:
                    w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                    if (in->imm_u64 > 0) {
                        w_i32_const(&body, (int32_t)in->imm_u64);
                        db_u8(&body, 0x6Au);
                    }
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                case IR_INDEX_PTR: {
                    w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                    if (in->imm_u64 == 0u) {
                        /* base unchanged */
                    } else if (const_kind[in->b] == WCK_INT) {
                        int32_t off = (int32_t)((uint64_t)const_val[in->b] * in->imm_u64);
                        if (off != 0) {
                            w_i32_const(&body, off);
                            db_u8(&body, 0x6Au);
                        }
                    } else {
                        uint32_t sh = 0u;
                        w_read_slot(&ctx, (uint32_t)in->b, 0x7Fu);
                        if (in->imm_u64 == 1u) {
                            /* no scale */
                        } else if (w_is_pow2_u64(in->imm_u64, &sh)) {
                            w_i32_const(&body, (int32_t)sh);
                            db_u8(&body, 0x74u); /* i32.shl */
                        } else {
                            w_i32_const(&body, (int32_t)in->imm_u64);
                            db_u8(&body, 0x6Cu); /* i32.mul */
                        }
                        db_u8(&body, 0x6Au); /* i32.add */
                    }
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                }
                case IR_FENCE:
                    break;
                case IR_TRAP:
                    db_u8(&body, 0x00u); /* unreachable */
                    break;
                case IR_SIMD_DOT_F32:
                case IR_SIMD_DOT_F64:
                case IR_SIMD_BLEND_PREMUL:
                    db_u8(&body, 0x00u); /* guarded in std.simd/std.image to x86_64/aarch64 */
                    break;
                case IR_ATOMIC_LOAD: {
                    const Type *lt = in->src_type ? in->src_type : dt;
                    w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                    w_emit_load(&body, lt, 0);
                    w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(lt));
                    break;
                }
                case IR_ATOMIC_STORE: {
                    const Type *vt = in->src_type ? in->src_type : fn->slots[in->b].type;
                    w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                    w_read_slot(&ctx, (uint32_t)in->b, w_valtype(vt));
                    w_emit_store(&body, vt, 0);
                    w_peep_reset(&ctx);
                    break;
                }
                case IR_ATOMIC_FAA: {
                    const Type *vt = in->src_type ? in->src_type : dt;
                    uint8_t wt = w_valtype(vt);
                    w_peep_reset(&ctx);
                    w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                    w_local_set(&body, tmp_local);
                    w_local_get(&body, tmp_local);
                    w_emit_load(&body, vt, 0);
                    w_write_slot(&ctx, (uint32_t)in->dst, wt);
                    w_local_get(&body, tmp_local);
                    w_read_slot(&ctx, (uint32_t)in->dst, wt);
                    w_read_slot(&ctx, (uint32_t)in->b, wt);
                    db_u8(&body, (wt == 0x7Eu) ? 0x7Cu : 0x6Au); /* i64.add / i32.add */
                    w_emit_store(&body, vt, 0);
                    w_peep_reset(&ctx);
                    break;
                }
                case IR_ATOMIC_CAS: {
                    const Type *vt = in->src_type ? in->src_type : dt;
                    uint8_t wt = w_valtype(vt);
                    w_peep_reset(&ctx);
                    w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                    w_local_set(&body, tmp_local);
                    w_local_get(&body, tmp_local);
                    w_emit_load(&body, vt, 0);
                    w_write_slot(&ctx, (uint32_t)in->dst, wt);
                    w_read_slot(&ctx, (uint32_t)in->dst, wt);
                    w_read_slot(&ctx, (uint32_t)in->b, wt);
                    db_u8(&body, (wt == 0x7Eu) ? 0x51u : 0x46u); /* i64.eq / i32.eq */
                    db_u8(&body, 0x04u); db_u8(&body, 0x40u); /* if void */
                    w_local_get(&body, tmp_local);
                    w_read_slot(&ctx, (uint32_t)in->args[0], wt);
                    w_emit_store(&body, vt, 0);
                    db_u8(&body, 0x0Bu); /* end */
                    w_peep_reset(&ctx);
                    break;
                }
                case IR_LOAD: {
                    const Type *lt = in->src_type ? in->src_type : dt;
                    if (w_is_agg(lt) && slot_mem[in->dst] != UINT32_MAX) {
                        w_peep_reset(&ctx);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_local_set(&body, cpy_dst_local);
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        w_local_set(&body, tmp_local);
                        w_emit_memcpy_const(&body, w_type_size(lt), cpy_dst_local, tmp_local, cpy_idx_local);
                        w_local_get(&body, cpy_dst_local);
                        w_ctx_local_set(&ctx, (uint32_t)in->dst);
                    } else {
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        w_emit_load(&body, lt, 0);
                        w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(lt));
                    }
                    break;
                }
                case IR_STORE: {
                    const Type *vt = in->src_type ? in->src_type : fn->slots[in->b].type;
                    if (w_is_agg(vt)) {
                        w_peep_reset(&ctx);
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        w_local_set(&body, cpy_dst_local);
                        w_read_ptr_or_agg(&ctx, (uint32_t)in->b);
                        w_local_set(&body, tmp_local);
                        w_emit_memcpy_const(&body, w_type_size(vt), cpy_dst_local, tmp_local, cpy_idx_local);
                    } else {
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        w_read_slot(&ctx, (uint32_t)in->b, w_valtype(vt));
                        w_emit_store(&body, vt, 0);
                        w_peep_reset(&ctx);
                    }
                    break;
                }
                case IR_STR_PTR:
                    w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                    db_u8(&body, 0x28u); w_uleb(&body, 2); w_uleb(&body, 0);
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                case IR_STR_LEN:
                    w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                    db_u8(&body, 0x28u); w_uleb(&body, 2); w_uleb(&body, 4);
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                case IR_CAST:
                    w_read_slot(&ctx, (uint32_t)in->a, dvt);
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                case IR_ADD: case IR_SUB: case IR_MUL: case IR_DIV: case IR_MOD:
                case IR_AND: case IR_OR:  case IR_XOR: case IR_SHL: case IR_SHR: {
                    bool is64 = (dvt == 0x7Eu);
                    bool sg = dt && dt->is_signed;
                    bool bc = (const_kind[in->b] == WCK_INT);
                    uint64_t bv = bc ? (is64 ? const_val[in->b] : (uint32_t)const_val[in->b]) : 0u;
                    uint32_t sh = 0u;
                    /* Algebraic identities & power-of-2 strength reduction. */
                    if (bc && ((in->op == IR_ADD || in->op == IR_SUB || in->op == IR_OR ||
                                in->op == IR_XOR || in->op == IR_SHL || in->op == IR_SHR) && bv == 0u)) {
                        w_read_slot(&ctx, (uint32_t)in->a, dvt);
                        w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                        break;
                    }
                    if (bc && (in->op == IR_MUL || in->op == IR_DIV) && bv == 1u) {
                        w_read_slot(&ctx, (uint32_t)in->a, dvt);
                        w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                        break;
                    }
                    if (bc && (in->op == IR_MUL || in->op == IR_AND) && bv == 0u) {
                        w_peep_reset(&ctx);
                        if (is64) w_i64_const(&body, 0); else w_i32_const(&body, 0);
                        w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                        break;
                    }
                    if (bc && in->op == IR_MUL && w_is_pow2_u64(bv, &sh)) {
                        w_read_slot(&ctx, (uint32_t)in->a, dvt);
                        if (is64) { w_i64_const(&body, (int64_t)sh); db_u8(&body, 0x86u); }
                        else      { w_i32_const(&body, (int32_t)sh); db_u8(&body, 0x74u); }
                        w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                        break;
                    }
                    if (bc && !sg && in->op == IR_DIV && w_is_pow2_u64(bv, &sh)) {
                        w_read_slot(&ctx, (uint32_t)in->a, dvt);
                        if (is64) { w_i64_const(&body, (int64_t)sh); db_u8(&body, 0x88u); }
                        else      { w_i32_const(&body, (int32_t)sh); db_u8(&body, 0x76u); }
                        w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                        break;
                    }
                    if (bc && !sg && in->op == IR_MOD && w_is_pow2_u64(bv, &sh)) {
                        w_read_slot(&ctx, (uint32_t)in->a, dvt);
                        if (is64) { w_i64_const(&body, (int64_t)(bv - 1u)); db_u8(&body, 0x83u); }
                        else      { w_i32_const(&body, (int32_t)(bv - 1u)); db_u8(&body, 0x71u); }
                        w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                        break;
                    }
                    uint8_t op = 0;
                    w_read_slot(&ctx, (uint32_t)in->a, dvt);
                    w_read_slot(&ctx, (uint32_t)in->b, dvt);
                    if (in->op == IR_ADD) op = is64 ? 0x7Cu : 0x6Au;
                    else if (in->op == IR_SUB) op = is64 ? 0x7Du : 0x6Bu;
                    else if (in->op == IR_MUL) op = is64 ? 0x7Eu : 0x6Cu;
                    else if (in->op == IR_DIV) op = is64 ? (sg ? 0x7Fu : 0x80u) : (sg ? 0x6Du : 0x6Eu);
                    else if (in->op == IR_MOD) op = is64 ? (sg ? 0x81u : 0x82u) : (sg ? 0x6Fu : 0x70u);
                    else if (in->op == IR_AND) op = is64 ? 0x83u : 0x71u;
                    else if (in->op == IR_OR)  op = is64 ? 0x84u : 0x72u;
                    else if (in->op == IR_XOR) op = is64 ? 0x85u : 0x73u;
                    else if (in->op == IR_SHL) op = is64 ? 0x86u : 0x74u;
                    else op = is64 ? (sg ? 0x87u : 0x88u) : (sg ? 0x75u : 0x76u);
                    db_u8(&body, op);
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                }
                case IR_NEG:
                    w_peep_reset(&ctx);
                    if (dvt == 0x7Eu) { w_i64_const(&body, 0); w_read_slot(&ctx, (uint32_t)in->a, 0x7Eu); db_u8(&body, 0x7Du); }
                    else              { w_i32_const(&body, 0); w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu); db_u8(&body, 0x6Bu); }
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                case IR_NOT:
                    if (dt && dt->kind == TY_BOOL) {
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        db_u8(&body, 0x45u); /* i32.eqz */
                        w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    } else if (dvt == 0x7Eu) {
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Eu);
                        db_u8(&body, 0x42u); db_u8(&body, 0x7Fu); /* i64.const -1 */
                        db_u8(&body, 0x85u); /* i64.xor */
                        w_write_slot(&ctx, (uint32_t)in->dst, 0x7Eu);
                    } else {
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        db_u8(&body, 0x41u); db_u8(&body, 0x7Fu); /* i32.const -1 */
                        db_u8(&body, 0x73u); /* i32.xor */
                        if (dt && dt->size == 1u) { db_u8(&body, 0x41u); w_sleb(&body, 0xFF); db_u8(&body, 0x71u); }
                        else if (dt && dt->size == 2u) { db_u8(&body, 0x41u); w_sleb(&body, 0xFFFF); db_u8(&body, 0x71u); }
                        w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    }
                    break;
                case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: {
                    bool is64 = (dvt == 0x7Cu);
                    uint8_t op = 0;
                    w_read_slot(&ctx, (uint32_t)in->a, dvt);
                    w_read_slot(&ctx, (uint32_t)in->b, dvt);
                    if (in->op == IR_FADD)      op = is64 ? 0xA0u : 0x92u;
                    else if (in->op == IR_FSUB) op = is64 ? 0xA1u : 0x93u;
                    else if (in->op == IR_FMUL) op = is64 ? 0xA2u : 0x94u;
                    else                        op = is64 ? 0xA3u : 0x95u;
                    db_u8(&body, op);
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                }
                case IR_FNEG:
                    w_read_slot(&ctx, (uint32_t)in->a, dvt);
                    db_u8(&body, (dvt == 0x7Cu) ? 0x9Au : 0x8Cu);
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                case IR_ITOF: {
                    const Type *at = fn->slots[in->a].type;
                    bool src64 = (w_valtype(at) == 0x7Eu);
                    bool sg = at && at->is_signed;
                    w_read_slot(&ctx, (uint32_t)in->a, src64 ? 0x7Eu : 0x7Fu);
                    if (dvt == 0x7Cu) db_u8(&body, src64 ? (sg ? 0xB9u : 0xBAu) : (sg ? 0xB7u : 0xB8u));
                    else              db_u8(&body, src64 ? (sg ? 0xB4u : 0xB5u) : (sg ? 0xB2u : 0xB3u));
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                }
                case IR_FTOI: {
                    const Type *at = fn->slots[in->a].type;
                    bool src64 = (w_valtype(at) == 0x7Cu);
                    bool sg = dt && dt->is_signed;
                    w_read_slot(&ctx, (uint32_t)in->a, src64 ? 0x7Cu : 0x7Du);
                    if (dvt == 0x7Eu) db_u8(&body, src64 ? (sg ? 0xB0u : 0xB1u) : (sg ? 0xAEu : 0xAFu));
                    else              db_u8(&body, src64 ? (sg ? 0xAAu : 0xABu) : (sg ? 0xA8u : 0xA9u));
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                }
                case IR_FCAST: {
                    const Type *at = fn->slots[in->a].type;
                    bool src64 = (w_valtype(at) == 0x7Cu);
                    w_read_slot(&ctx, (uint32_t)in->a, src64 ? 0x7Cu : 0x7Du);
                    if (dvt == 0x7Cu && !src64) db_u8(&body, 0xBBu);
                    else if (dvt == 0x7Du && src64) db_u8(&body, 0xB6u);
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                    break;
                }
                case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
                case IR_FCMP_LE: case IR_FCMP_GT: case IR_FCMP_GE: {
                    bool is64 = (svt == 0x7Cu);
                    uint8_t op = 0;
                    w_read_slot(&ctx, (uint32_t)in->a, svt);
                    w_read_slot(&ctx, (uint32_t)in->b, svt);
                    if (in->op == IR_FCMP_EQ)      op = is64 ? 0x61u : 0x5Bu;
                    else if (in->op == IR_FCMP_NE) op = is64 ? 0x62u : 0x5Cu;
                    else if (in->op == IR_FCMP_LT) op = is64 ? 0x63u : 0x5Du;
                    else if (in->op == IR_FCMP_GT) op = is64 ? 0x64u : 0x5Eu;
                    else if (in->op == IR_FCMP_LE) op = is64 ? 0x65u : 0x5Fu;
                    else                           op = is64 ? 0x66u : 0x60u;
                    db_u8(&body, op);
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                }
                case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
                case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                    bool is64 = (svt == 0x7Eu);
                    bool sg = st && st->is_signed;
                    uint8_t op = 0;
                    w_read_slot(&ctx, (uint32_t)in->a, svt);
                    w_read_slot(&ctx, (uint32_t)in->b, svt);
                    if (in->op == IR_CMP_EQ)      op = is64 ? 0x51u : 0x46u;
                    else if (in->op == IR_CMP_NE) op = is64 ? 0x52u : 0x47u;
                    else if (in->op == IR_CMP_LT) op = is64 ? (sg ? 0x53u : 0x54u) : (sg ? 0x48u : 0x49u);
                    else if (in->op == IR_CMP_GT) op = is64 ? (sg ? 0x55u : 0x56u) : (sg ? 0x4Au : 0x4Bu);
                    else if (in->op == IR_CMP_LE) op = is64 ? (sg ? 0x57u : 0x58u) : (sg ? 0x4Cu : 0x4Du);
                    else                          op = is64 ? (sg ? 0x59u : 0x5Au) : (sg ? 0x4Eu : 0x4Fu);
                    db_u8(&body, op);
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                }
                case IR_JMP: {
                    uint32_t tb = (in->label_id < max_lbl) ? lbl_to_blk[in->label_id] : 0u;
                    w_peep_reset(&ctx);
                    if (use_stack) {
                        bool is_last = (ii >= fn->instr_count || fn->instrs[ii].op == IR_LABEL);
                        if (tb == cur_blk + 1u && is_last) break; /* pure fallthrough */
                        bool want_loop = (tb <= cur_blk);
                        uint32_t depth = 0u;
                        for (int32_t k = (int32_t)sp - 1; k >= 0; k--) {
                            if (stk[k].is_loop == want_loop && stk[k].target == tb) {
                                depth = (sp - 1u) - (uint32_t)k;
                                break;
                            }
                        }
                        db_u8(&body, 0x0Cu); w_uleb(&body, depth);
                    } else {
                        w_i32_const(&body, (int32_t)tb);
                        w_local_set(&body, pc_local);
                        db_u8(&body, 0x0Cu); w_uleb(&body, loop_depth_base - cur_blk);
                    }
                    break;
                }
                case IR_JMP_IF:
                case IR_JMP_UNLESS: {
                    uint32_t tb = (in->label_id < max_lbl) ? lbl_to_blk[in->label_id] : 0u;
                    if (use_stack) {
                        bool is_last = (ii >= fn->instr_count || fn->instrs[ii].op == IR_LABEL);
                        if (tb == cur_blk + 1u && is_last) break;
                        bool want_loop = (tb <= cur_blk);
                        uint32_t depth = 0u;
                        for (int32_t k = (int32_t)sp - 1; k >= 0; k--) {
                            if (stk[k].is_loop == want_loop && stk[k].target == tb) {
                                depth = (sp - 1u) - (uint32_t)k;
                                break;
                            }
                        }
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        if (in->op == IR_JMP_UNLESS) db_u8(&body, 0x45u);
                        db_u8(&body, 0x0Du); w_uleb(&body, depth); /* br_if */
                        w_peep_reset(&ctx);
                    } else {
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        if (in->op == IR_JMP_UNLESS) db_u8(&body, 0x45u);
                        db_u8(&body, 0x04u); db_u8(&body, 0x40u);
                        w_i32_const(&body, (int32_t)tb);
                        w_local_set(&body, pc_local);
                        db_u8(&body, 0x0Cu); w_uleb(&body, loop_depth_base - cur_blk + 1u);
                        db_u8(&body, 0x0Bu);
                        w_peep_reset(&ctx);
                    }
                    break;
                }
                case IR_LOAD_GLOBAL: {
                    w_peep_reset(&ctx);
                    const Type *gt = dt ? dt : mod->globals[in->sym_index].type;
                    w_i32_const(&body, (int32_t)glob_offs[in->sym_index]);
                    w_emit_load(&body, gt, 0);
                    w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(gt));
                    break;
                }
                case IR_STORE_GLOBAL: {
                    const Type *gt = in->src_type ? in->src_type : mod->globals[in->sym_index].type;
                    w_peep_reset(&ctx);
                    w_i32_const(&body, (int32_t)glob_offs[in->sym_index]);
                    w_read_slot(&ctx, (uint32_t)in->a, w_valtype(gt));
                    w_emit_store(&body, gt, 0);
                    w_peep_reset(&ctx);
                    break;
                }
                case IR_ADDR_GLOBAL:
                    w_peep_reset(&ctx);
                    w_i32_const(&body, (int32_t)glob_offs[in->sym_index]);
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                case IR_ADDR_FN:
                    w_peep_reset(&ctx);
                    w_i32_const(&body, 0);
                    w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    break;
                case IR_CALL_IND:
                    w_peep_reset(&ctx);
                    db_u8(&body, 0x00u); /* unreachable (indirect fn ptr call unsupported on wasm32) */
                    break;
                case IR_CALL: {
                    const IrFunc *callee = &mod->funcs[in->sym_index];
                    for (uint32_t a = 0; a < in->arg_count; a++) {
                        int32_t as = in->args[a];
                        const Type *pt = callee->slots[a].type;
                        if (w_is_agg(pt)) w_read_ptr_or_agg(&ctx, (uint32_t)as);
                        else              w_read_slot(&ctx, (uint32_t)as, w_valtype(pt));
                    }
                    db_u8(&body, 0x10u); w_uleb(&body, imp_count + in->sym_index);
                    w_peep_reset(&ctx);
                    if (callee->ret_type && callee->ret_type->kind != TY_VOID && in->dst >= 0) {
                        if (w_is_agg(callee->ret_type) && slot_mem[in->dst] != UINT32_MAX) {
                            w_local_set(&body, tmp_local);
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                            w_local_set(&body, cpy_dst_local);
                            w_emit_memcpy_const(&body, w_type_size(callee->ret_type), cpy_dst_local, tmp_local, cpy_idx_local);
                            w_local_get(&body, cpy_dst_local);
                            w_ctx_local_set(&ctx, (uint32_t)in->dst);
                        } else {
                            w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(callee->ret_type));
                        }
                    }
                    break;
                }
                case IR_RET:
                    w_peep_reset(&ctx);
                    if (frame_sz > 0) {
                        w_local_get(&body, fp_local);
                        db_u8(&body, 0x24u); w_uleb(&body, 0);
                    }
                    if (fn->ret_type && fn->ret_type->kind != TY_VOID && in->a >= 0) {
                        w_read_slot(&ctx, (uint32_t)in->a, w_valtype(fn->ret_type));
                    }
                    db_u8(&body, 0x0Fu);
                    w_peep_reset(&ctx);
                    break;
                case IR_EXTERN_CALL: {
                    const IrExtern *ext = (in->sym_index < mod->extern_count) ? &mod->externs[in->sym_index] : NULL;
                    uint8_t builtin_op = w_builtin_opcode(ext);
                    if (builtin_op != 0u) {
                        for (uint32_t a = 0; a < in->arg_count; a++) {
                            int32_t as = in->args[a];
                            const Type *pt = (a < ext->param_count) ? ext->param_types[a] : fn->slots[as].type;
                            w_read_slot(&ctx, (uint32_t)as, w_valtype(pt));
                        }
                        db_u8(&body, builtin_op);
                        w_peep_reset(&ctx);
                        if (ext->ret_type && ext->ret_type->kind != TY_VOID && in->dst >= 0) {
                            w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(ext->ret_type));
                        }
                        break;
                    }
                    uint32_t mapped = (in->sym_index < mod->extern_count) ? ext_to_imp[in->sym_index] : UINT32_MAX;
                    if (mapped == UINT32_MAX) {
                        if (diags) {
                            SourceSpan spn = { mod->source_file, in->line ? in->line : 1u, 1, 0, 1 };
                            diag_error(diags, 55, spn, str_view("", 0), "indeks extern wasm32 tidak valid");
                        }
                        ok = false;
                        break;
                    }
                    for (uint32_t a = 0; a < in->arg_count; a++) {
                        int32_t as = in->args[a];
                        const Type *pt = (a < ext->param_count) ? ext->param_types[a] : fn->slots[as].type;
                        if (w_is_agg(pt)) w_read_ptr_or_agg(&ctx, (uint32_t)as);
                        else              w_read_slot(&ctx, (uint32_t)as, w_valtype(pt));
                    }
                    db_u8(&body, 0x10u); w_uleb(&body, mapped);
                    w_peep_reset(&ctx);
                    if (ext->ret_type && ext->ret_type->kind != TY_VOID && in->dst >= 0) {
                        if (w_is_agg(ext->ret_type) && slot_mem[in->dst] != UINT32_MAX) {
                            w_local_set(&body, tmp_local);
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                            w_local_set(&body, cpy_dst_local);
                            w_emit_memcpy_const(&body, w_type_size(ext->ret_type), cpy_dst_local, tmp_local, cpy_idx_local);
                            w_local_get(&body, cpy_dst_local);
                            w_ctx_local_set(&ctx, (uint32_t)in->dst);
                        } else {
                            w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(ext->ret_type));
                        }
                    }
                    break;
                }
                case IR_FMT_BEGIN:
                    if (rt && rt->has_fmt && slot_mem[in->dst] != UINT32_MAX) {
                        w_peep_reset(&ctx);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        db_u8(&body, 0x10u); w_uleb(&body, rt->fn_fmt_begin);
                        db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 0);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_i32_const(&body, 0);
                        db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 4);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_ctx_local_set(&ctx, (uint32_t)in->dst);
                    }
                    break;
                case IR_FMT_APPEND_STR:
                    if (rt && rt->has_fmt && slot_mem[in->dst] != UINT32_MAX) {
                        w_peep_reset(&ctx);
                        w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                        w_local_set(&body, tmp_local);
                        w_local_get(&body, tmp_local); db_u8(&body, 0x28u); w_uleb(&body, 2); w_uleb(&body, 0);
                        w_local_get(&body, tmp_local); db_u8(&body, 0x28u); w_uleb(&body, 2); w_uleb(&body, 4);
                        db_u8(&body, 0x10u); w_uleb(&body, rt->fn_fmt_str);
                        w_local_set(&body, tmp_local);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        db_u8(&body, 0x28u); w_uleb(&body, 2); w_uleb(&body, 4);
                        w_local_get(&body, tmp_local);
                        db_u8(&body, 0x6Au);
                        db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 4);
                        w_peep_reset(&ctx);
                    }
                    break;
                case IR_FMT_APPEND_INT:
                    if (rt && rt->has_fmt && slot_mem[in->dst] != UINT32_MAX) {
                        uint32_t md = (in->src_type && in->src_type->kind == TY_BOOL) ? 2u :
                                      (in->src_type && in->src_type->is_signed) ? 1u : 0u;
                        w_peep_reset(&ctx);
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Eu);
                        w_i32_const(&body, (int32_t)md);
                        db_u8(&body, 0x10u); w_uleb(&body, rt->fn_fmt_int);
                        w_local_set(&body, tmp_local);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        db_u8(&body, 0x28u); w_uleb(&body, 2); w_uleb(&body, 4);
                        w_local_get(&body, tmp_local);
                        db_u8(&body, 0x6Au);
                        db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 4);
                        w_peep_reset(&ctx);
                    }
                    break;
                case IR_FMT_FINISH:
                    break;
                case IR_UI_SET_TEXT:
                    if (rt && rt->has_czi) {
                        w_peep_reset(&ctx);
                        w_i32_const(&body, (int32_t)in->imm_u64);
                        w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                        w_local_set(&body, tmp_local);
                        w_local_get(&body, tmp_local); db_u8(&body, 0x28u); w_uleb(&body, 2); w_uleb(&body, 0);
                        w_local_get(&body, tmp_local); db_u8(&body, 0x28u); w_uleb(&body, 2); w_uleb(&body, 4);
                        db_u8(&body, 0x10u); w_uleb(&body, rt->imp_ui_set_text);
                        w_peep_reset(&ctx);
                    }
                    break;
                case IR_UI_GET_TEXT:
                    if (rt && rt->has_czi && slot_mem[in->dst] != UINT32_MAX) {
                        w_peep_reset(&ctx);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_i32_const(&body, (int32_t)rt->ui_scratch_addr);
                        db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 0);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_i32_const(&body, (int32_t)in->imm_u64);
                        w_i32_const(&body, (int32_t)rt->ui_scratch_addr);
                        w_i32_const(&body, (int32_t)(CZ_UI_TEXT_CAP - 1u));
                        db_u8(&body, 0x10u); w_uleb(&body, rt->imp_ui_get_text);
                        db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 4);
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_ctx_local_set(&ctx, (uint32_t)in->dst);
                    }
                    break;
                case IR_UI_SET_VALUE:
                    if (rt && rt->has_czi) {
                        w_peep_reset(&ctx);
                        w_i32_const(&body, (int32_t)in->imm_u64);
                        w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                        db_u8(&body, 0x10u); w_uleb(&body, rt->imp_ui_set_value);
                        w_peep_reset(&ctx);
                    }
                    break;
                case IR_UI_GET_VALUE:
                    if (rt && rt->has_czi) {
                        w_peep_reset(&ctx);
                        w_i32_const(&body, (int32_t)in->imm_u64);
                        db_u8(&body, 0x10u); w_uleb(&body, rt->imp_ui_get_value);
                        w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                    }
                    break;
                case IR_UI_MARK_DIRTY:
                    if (rt && rt->has_czi) {
                        w_peep_reset(&ctx);
                        w_i32_const(&body, (int32_t)in->imm_u64);
                        db_u8(&body, 0x10u); w_uleb(&body, rt->imp_ui_mark_dirty);
                        w_peep_reset(&ctx);
                    }
                    break;
                default:
                    break;
            }
            if (!ok) break;
        }
        if (use_stack) {
            while (sp > 0 && stk[sp - 1u].is_loop && stk[sp - 1u].end_pos == cur_blk + 1u) {
                db_u8(&body, 0x0Bu); /* end loop */
                sp--;
            }
        }
    }
    if (!use_stack) db_u8(&body, 0x0Bu); /* end dispatcher loop */

    if (frame_sz > 0) { w_local_get(&body, fp_local); db_u8(&body, 0x24u); w_uleb(&body, 0); }
    if (fn->ret_type && fn->ret_type->kind != TY_VOID) {
        uint8_t rvt = w_valtype(fn->ret_type);
        if (rvt == 0x7Eu) w_i64_const(&body, 0);
        else if (rvt == 0x7Du) { uint32_t z = 0; db_u8(&body, 0x43u); db_bytes(&body, &z, 4); }
        else if (rvt == 0x7Cu) { uint64_t z = 0; db_u8(&body, 0x44u); db_bytes(&body, &z, 8); }
        else w_i32_const(&body, 0);
    }
    db_u8(&body, 0x0Bu); /* end func */

    w_uleb(code_out, locals.len + body.len);
    db_bytes(code_out, locals.data, locals.len);
    db_bytes(code_out, body.data, body.len);

    free(stk); free(opens);
    free(plan.loop_end); free(plan.open_at);
    direct_bin_destroy(&locals);
    direct_bin_destroy(&body);
    free(lbl_to_blk); free(need_mem); free(slot_mem);
    free(def_cnt); free(const_kind); free(const_val);
    return ok;
}

bool direct_emit_wasm32(const IrModule *mod, DirectBin *out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    if (!mod) return false;

    DirectUiLayout ul;
    memset(&ul, 0, sizeof(ul));
    WasmRtInfo rt;
    memset(&rt, 0, sizeof(rt));
    rt.has_fmt = mod->needs_fmt_rt;
    rt.has_czi = build_direct_ui_layout(mod, &ul);

    DirectBin data_buf; memset(&data_buf, 0, sizeof(data_buf));
    uint32_t data_base = 16u;
    uint32_t *str_offs = (uint32_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint32_t));
    uint32_t *glob_offs = (uint32_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        if (mod->strings[i].data.len >= 8u) db_pad_to(&data_buf, 8u);
        str_offs[i] = data_base + (uint32_t)data_buf.len;
        if (mod->strings[i].data.len > 0) db_bytes(&data_buf, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&data_buf, 0);
    }
    if (rt.has_fmt) {
        rt.rt_true_addr = data_base + (uint32_t)data_buf.len;
        db_bytes(&data_buf, "true", 4);
        rt.rt_false_addr = data_base + (uint32_t)data_buf.len;
        db_bytes(&data_buf, "false", 5);
    }
    db_pad_to(&data_buf, 8u);
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_offs[i] = data_base + (uint32_t)data_buf.len;
        db_u64(&data_buf, mod->globals[i].init_u64);
    }
    uint32_t bss_cur = (uint32_t)align_up(data_base + data_buf.len + 16u, 8u);
    if (rt.has_fmt) {
        rt.fmt_pos_addr = bss_cur; bss_cur += 8u;
        rt.fmt_buf_addr = bss_cur; bss_cur += 16384u;
        rt.fmt_tmp_addr = bss_cur; bss_cur += 32u;
    }
    if (rt.has_czi) {
        rt.ui_scratch_addr = bss_cur; bss_cur += (uint32_t)CZ_UI_TEXT_CAP;
    }
    uint32_t sp_init = (uint32_t)align_up(bss_cur + 16u, 16u);

    DirectBin sec_type, sec_imp, sec_func, sec_mem, sec_glob, sec_exp, sec_code, sec_data;
    memset(&sec_type, 0, sizeof(sec_type)); memset(&sec_imp, 0, sizeof(sec_imp));
    memset(&sec_func, 0, sizeof(sec_func)); memset(&sec_mem, 0, sizeof(sec_mem));
    memset(&sec_glob, 0, sizeof(sec_glob)); memset(&sec_exp, 0, sizeof(sec_exp));
    memset(&sec_code, 0, sizeof(sec_code)); memset(&sec_data, 0, sizeof(sec_data));

    uint32_t *ext_to_imp = (uint32_t *)malloc((mod->extern_count ? mod->extern_count : 1u) * sizeof(uint32_t));
    for (uint32_t ei = 0; ei < mod->extern_count; ei++) ext_to_imp[ei] = UINT32_MAX;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        for (uint32_t ii = 0; ii < fn->instr_count; ii++) {
            const IrInstr *in = &fn->instrs[ii];
            if (in->op == IR_EXTERN_CALL && in->sym_index < mod->extern_count &&
                ext_to_imp[in->sym_index] == UINT32_MAX &&
                w_builtin_opcode(&mod->externs[in->sym_index]) == 0u) {
                ext_to_imp[in->sym_index] = 0u;
            }
        }
    }
    uint32_t ext_imp_count = 0;
    for (uint32_t ei = 0; ei < mod->extern_count; ei++) {
        if (ext_to_imp[ei] != UINT32_MAX) ext_to_imp[ei] = ext_imp_count++;
    }
    uint32_t ui_imp_count = rt.has_czi ? 5u : 0u;
    uint32_t imp_count = ext_imp_count + ui_imp_count;
    uint32_t fmt_fn_count = rt.has_fmt ? 3u : 0u;
    uint32_t czi_fn_count = rt.has_czi ? 3u : 0u;
    uint32_t total_defs = mod->func_count + 2u + fmt_fn_count + czi_fn_count;
    uint32_t total_types = imp_count + mod->func_count + 2u + (rt.has_fmt ? 3u : 0u) + (rt.has_czi ? 1u : 0u);

    w_uleb(&sec_type, total_types);
    if (imp_count > 0) w_uleb(&sec_imp, imp_count);
    for (uint32_t ei = 0; ei < mod->extern_count; ei++) {
        if (ext_to_imp[ei] == UINT32_MAX) continue;
        const IrExtern *ext = &mod->externs[ei];
        db_u8(&sec_type, 0x60u);
        w_uleb(&sec_type, ext->param_count);
        for (uint32_t p = 0; p < ext->param_count; p++) db_u8(&sec_type, w_valtype(ext->param_types[p]));
        if (ext->ret_type && ext->ret_type->kind != TY_VOID) {
            w_uleb(&sec_type, 1); db_u8(&sec_type, w_valtype(ext->ret_type));
        } else {
            w_uleb(&sec_type, 0);
        }
        const char *mname = (ext->lib_name.len > 0) ? ext->lib_name.data : "env";
        size_t mlen = (ext->lib_name.len > 0) ? ext->lib_name.len : 3u;
        w_str(&sec_imp, mname, mlen);
        w_str(&sec_imp, ext->sym_name.data, ext->sym_name.len);
        db_u8(&sec_imp, 0x00u);
        w_uleb(&sec_imp, ext_to_imp[ei]);
    }
    if (rt.has_czi) {
        rt.imp_ui_set_text   = ext_imp_count + 0u;
        rt.imp_ui_get_text   = ext_imp_count + 1u;
        rt.imp_ui_set_value  = ext_imp_count + 2u;
        rt.imp_ui_get_value  = ext_imp_count + 3u;
        rt.imp_ui_mark_dirty = ext_imp_count + 4u;
        /* set_text(i32,i32,i32)->() */
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 3); db_u8(&sec_type, 0x7Fu); db_u8(&sec_type, 0x7Fu); db_u8(&sec_type, 0x7Fu); w_uleb(&sec_type, 0);
        w_str(&sec_imp, "cz_ui", 5); w_str(&sec_imp, "set_text", 8); db_u8(&sec_imp, 0x00u); w_uleb(&sec_imp, rt.imp_ui_set_text);
        /* get_text(i32,i32,i32)->i32 */
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 3); db_u8(&sec_type, 0x7Fu); db_u8(&sec_type, 0x7Fu); db_u8(&sec_type, 0x7Fu); w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu);
        w_str(&sec_imp, "cz_ui", 5); w_str(&sec_imp, "get_text", 8); db_u8(&sec_imp, 0x00u); w_uleb(&sec_imp, rt.imp_ui_get_text);
        /* set_value(i32,i32)->() */
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 2); db_u8(&sec_type, 0x7Fu); db_u8(&sec_type, 0x7Fu); w_uleb(&sec_type, 0);
        w_str(&sec_imp, "cz_ui", 5); w_str(&sec_imp, "set_value", 9); db_u8(&sec_imp, 0x00u); w_uleb(&sec_imp, rt.imp_ui_set_value);
        /* get_value(i32)->i32 */
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu); w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu);
        w_str(&sec_imp, "cz_ui", 5); w_str(&sec_imp, "get_value", 9); db_u8(&sec_imp, 0x00u); w_uleb(&sec_imp, rt.imp_ui_get_value);
        /* mark_dirty(i32)->() */
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu); w_uleb(&sec_type, 0);
        w_str(&sec_imp, "cz_ui", 5); w_str(&sec_imp, "mark_dirty", 10); db_u8(&sec_imp, 0x00u); w_uleb(&sec_imp, rt.imp_ui_mark_dirty);
    }

    w_uleb(&sec_func, total_defs);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        db_u8(&sec_type, 0x60u);
        w_uleb(&sec_type, fn->param_count);
        for (uint32_t p = 0; p < fn->param_count; p++) db_u8(&sec_type, w_valtype(fn->slots[p].type));
        if (fn->ret_type && fn->ret_type->kind != TY_VOID) {
            w_uleb(&sec_type, 1); db_u8(&sec_type, w_valtype(fn->ret_type));
        } else {
            w_uleb(&sec_type, 0);
        }
        w_uleb(&sec_func, imp_count + fi);
    }
    uint32_t ty_cursor = imp_count + mod->func_count;
    uint32_t ty_alloc = ty_cursor++;
    db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 2); db_u8(&sec_type, 0x7Fu); db_u8(&sec_type, 0x7Fu);
    w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu);
    w_uleb(&sec_func, ty_alloc);
    uint32_t ty_void = ty_cursor++;
    db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 0); w_uleb(&sec_type, 0);
    w_uleb(&sec_func, ty_void);

    uint32_t next_fn_idx = imp_count + mod->func_count + 2u;
    if (rt.has_fmt) {
        rt.fn_fmt_begin = next_fn_idx++;
        rt.fn_fmt_str   = next_fn_idx++;
        rt.fn_fmt_int   = next_fn_idx++;
        uint32_t ty_fb = ty_cursor++;
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 0); w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu);
        w_uleb(&sec_func, ty_fb);
        uint32_t ty_fs = ty_cursor++;
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 2); db_u8(&sec_type, 0x7Fu); db_u8(&sec_type, 0x7Fu); w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu);
        w_uleb(&sec_func, ty_fs);
        uint32_t ty_fi = ty_cursor++;
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 2); db_u8(&sec_type, 0x7Eu); db_u8(&sec_type, 0x7Fu); w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu);
        w_uleb(&sec_func, ty_fi);
    }
    uint32_t fn_czi_load = 0, fn_czi_event = 0, fn_czi_tick = 0;
    if (rt.has_czi) {
        fn_czi_load  = next_fn_idx++;
        fn_czi_event = next_fn_idx++;
        fn_czi_tick  = next_fn_idx++;
        uint32_t ty_ev = ty_cursor++;
        db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu); w_uleb(&sec_type, 0);
        w_uleb(&sec_func, ty_void);
        w_uleb(&sec_func, ty_ev);
        w_uleb(&sec_func, ty_void);
    }

    uint32_t min_bytes = sp_init + 262144u + 131072u;
    uint32_t init_pages = (min_bytes + 65535u) / 65536u;
    if (init_pages < 7u) init_pages = 7u;
    w_uleb(&sec_mem, 1); db_u8(&sec_mem, 0x00u); w_uleb(&sec_mem, init_pages);

    uint32_t heap_base = sp_init + 262144u;
    w_uleb(&sec_glob, 3);
    db_u8(&sec_glob, 0x7Fu); db_u8(&sec_glob, 0x01u); w_i32_const(&sec_glob, (int32_t)sp_init); db_u8(&sec_glob, 0x0Bu);
    db_u8(&sec_glob, 0x7Fu); db_u8(&sec_glob, 0x00u); w_i32_const(&sec_glob, (int32_t)heap_base); db_u8(&sec_glob, 0x0Bu);
    db_u8(&sec_glob, 0x7Fu); db_u8(&sec_glob, 0x01u); w_i32_const(&sec_glob, (int32_t)heap_base); db_u8(&sec_glob, 0x0Bu);

    uint32_t exp_fn_count = 0;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (mod->funcs[fi].is_event) continue;
        if (!mod->export_roots_only || mod->funcs[fi].is_exported) exp_fn_count++;
    }
    w_uleb(&sec_exp, exp_fn_count + 4u + (rt.has_czi ? 3u : 0u));
    w_str(&sec_exp, "memory", 6); db_u8(&sec_exp, 0x02u); w_uleb(&sec_exp, 0);
    w_str(&sec_exp, "__heap_base", 11); db_u8(&sec_exp, 0x03u); w_uleb(&sec_exp, 1);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        if (fn->is_event) continue;
        if (mod->export_roots_only && !fn->is_exported) continue;
        w_str(&sec_exp, fn->name.data, fn->name.len);
        db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, imp_count + fi);
    }
    w_str(&sec_exp, "__cz_alloc", 10); db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, imp_count + mod->func_count);
    w_str(&sec_exp, "__cz_heap_reset", 15); db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, imp_count + mod->func_count + 1u);
    if (rt.has_czi) {
        w_str(&sec_exp, "cz_czi_load", 11); db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, fn_czi_load);
        w_str(&sec_exp, "cz_czi_event", 12); db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, fn_czi_event);
        w_str(&sec_exp, "cz_czi_tick", 11); db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, fn_czi_tick);
    }

    bool ok = true;
    w_uleb(&sec_code, total_defs);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (!w_emit_func_body(mod, fi, str_offs, glob_offs, ext_to_imp, imp_count, &rt, &sec_code, diags)) { ok = false; break; }
    }
    if (ok) {
        DirectBin ab; memset(&ab, 0, sizeof(ab));
        w_uleb(&ab, 1);
        w_uleb(&ab, 2); db_u8(&ab, 0x7Fu);
        w_local_get(&ab, 1); w_i32_const(&ab, 1); db_u8(&ab, 0x48u);
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u); w_i32_const(&ab, 1); w_local_set(&ab, 1); db_u8(&ab, 0x0Bu);
        w_local_get(&ab, 0); w_i32_const(&ab, 0); db_u8(&ab, 0x48u);
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u); w_i32_const(&ab, 0); w_local_set(&ab, 0); db_u8(&ab, 0x0Bu);
        w_local_get(&ab, 1); w_i32_const(&ab, 1); db_u8(&ab, 0x6Bu); w_local_set(&ab, 2);
        db_u8(&ab, 0x23u); w_uleb(&ab, 2); w_local_get(&ab, 2); db_u8(&ab, 0x6Au);
        w_local_get(&ab, 2); w_i32_const(&ab, -1); db_u8(&ab, 0x73u);
        db_u8(&ab, 0x71u);
        w_local_set(&ab, 3);
        w_local_get(&ab, 3); w_local_get(&ab, 0); db_u8(&ab, 0x6Au);
        w_local_get(&ab, 3); db_u8(&ab, 0x49u);
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u); w_i32_const(&ab, 0); db_u8(&ab, 0x0Fu); db_u8(&ab, 0x0Bu);
        w_local_get(&ab, 3); w_local_get(&ab, 0); db_u8(&ab, 0x6Au);
        db_u8(&ab, 0x3Fu); db_u8(&ab, 0x00u); w_i32_const(&ab, 16); db_u8(&ab, 0x74u);
        db_u8(&ab, 0x4Bu);
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u);
        w_local_get(&ab, 3); w_local_get(&ab, 0); db_u8(&ab, 0x6Au);
        db_u8(&ab, 0x3Fu); db_u8(&ab, 0x00u); w_i32_const(&ab, 16); db_u8(&ab, 0x74u);
        db_u8(&ab, 0x6Bu);
        w_i32_const(&ab, 65535); db_u8(&ab, 0x6Au);
        w_i32_const(&ab, 16); db_u8(&ab, 0x76u);
        db_u8(&ab, 0x40u); db_u8(&ab, 0x00u);
        w_i32_const(&ab, -1); db_u8(&ab, 0x46u);
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u); w_i32_const(&ab, 0); db_u8(&ab, 0x0Fu); db_u8(&ab, 0x0Bu);
        db_u8(&ab, 0x0Bu);
        w_local_get(&ab, 3); w_local_get(&ab, 0); db_u8(&ab, 0x6Au);
        db_u8(&ab, 0x24u); w_uleb(&ab, 2);
        w_local_get(&ab, 3);
        db_u8(&ab, 0x0Bu);
        w_uleb(&sec_code, ab.len);
        db_bytes(&sec_code, ab.data, ab.len);
        direct_bin_destroy(&ab);

        DirectBin rb; memset(&rb, 0, sizeof(rb));
        w_uleb(&rb, 0);
        db_u8(&rb, 0x23u); w_uleb(&rb, 1);
        db_u8(&rb, 0x24u); w_uleb(&rb, 2);
        db_u8(&rb, 0x0Bu);
        w_uleb(&sec_code, rb.len);
        db_bytes(&sec_code, rb.data, rb.len);
        direct_bin_destroy(&rb);

        if (rt.has_fmt) {
            /* __cz_fmt_begin() -> i32 */
            DirectBin fb; memset(&fb, 0, sizeof(fb));
            w_uleb(&fb, 0);
            w_i32_const(&fb, (int32_t)rt.fmt_pos_addr);
            db_u8(&fb, 0x28u); w_uleb(&fb, 2); w_uleb(&fb, 0);
            w_i32_const(&fb, 12288);
            db_u8(&fb, 0x4Bu); /* i32.gt_u */
            db_u8(&fb, 0x04u); db_u8(&fb, 0x40u);
            w_i32_const(&fb, (int32_t)rt.fmt_pos_addr);
            w_i32_const(&fb, 0);
            db_u8(&fb, 0x36u); w_uleb(&fb, 2); w_uleb(&fb, 0);
            db_u8(&fb, 0x0Bu);
            w_i32_const(&fb, (int32_t)rt.fmt_buf_addr);
            w_i32_const(&fb, (int32_t)rt.fmt_pos_addr);
            db_u8(&fb, 0x28u); w_uleb(&fb, 2); w_uleb(&fb, 0);
            db_u8(&fb, 0x6Au);
            db_u8(&fb, 0x0Bu);
            w_uleb(&sec_code, fb.len); db_bytes(&sec_code, fb.data, fb.len);
            direct_bin_destroy(&fb);

            /* __cz_fmt_str(ptr:i32, len:i32) -> i32 */
            DirectBin fs; memset(&fs, 0, sizeof(fs));
            w_uleb(&fs, 1); w_uleb(&fs, 2); db_u8(&fs, 0x7Fu); /* l2=pos, l3=i */
            w_i32_const(&fs, (int32_t)rt.fmt_pos_addr);
            db_u8(&fs, 0x28u); w_uleb(&fs, 2); w_uleb(&fs, 0);
            w_local_set(&fs, 2);
            w_i32_const(&fs, 0); w_local_set(&fs, 3);
            db_u8(&fs, 0x02u); db_u8(&fs, 0x40u);
            db_u8(&fs, 0x03u); db_u8(&fs, 0x40u);
            w_local_get(&fs, 3); w_local_get(&fs, 1); db_u8(&fs, 0x4Fu); /* i >=u len */
            db_u8(&fs, 0x0Du); w_uleb(&fs, 1);
            w_local_get(&fs, 2); w_i32_const(&fs, 16383); db_u8(&fs, 0x4Fu); /* pos >=u 16383 */
            db_u8(&fs, 0x0Du); w_uleb(&fs, 1);
            w_i32_const(&fs, (int32_t)rt.fmt_buf_addr); w_local_get(&fs, 2); db_u8(&fs, 0x6Au);
            w_local_get(&fs, 0); w_local_get(&fs, 3); db_u8(&fs, 0x6Au);
            db_u8(&fs, 0x2Du); w_uleb(&fs, 0); w_uleb(&fs, 0);
            db_u8(&fs, 0x3Au); w_uleb(&fs, 0); w_uleb(&fs, 0);
            w_local_get(&fs, 2); w_i32_const(&fs, 1); db_u8(&fs, 0x6Au); w_local_set(&fs, 2);
            w_local_get(&fs, 3); w_i32_const(&fs, 1); db_u8(&fs, 0x6Au); w_local_set(&fs, 3);
            db_u8(&fs, 0x0Cu); w_uleb(&fs, 0);
            db_u8(&fs, 0x0Bu); db_u8(&fs, 0x0Bu);
            w_i32_const(&fs, (int32_t)rt.fmt_pos_addr); w_local_get(&fs, 2);
            db_u8(&fs, 0x36u); w_uleb(&fs, 2); w_uleb(&fs, 0);
            w_local_get(&fs, 3);
            db_u8(&fs, 0x0Bu);
            w_uleb(&sec_code, fs.len); db_bytes(&sec_code, fs.data, fs.len);
            direct_bin_destroy(&fs);

            /* __cz_fmt_int(val:i64, mode:i32) -> i32 */
            DirectBin fi_b; memset(&fi_b, 0, sizeof(fi_b));
            w_uleb(&fi_b, 2);
            w_uleb(&fi_b, 2); db_u8(&fi_b, 0x7Fu); /* l2=neg, l3=ptr */
            w_uleb(&fi_b, 1); db_u8(&fi_b, 0x7Eu); /* l4=u */
            /* mode == 2 (bool) */
            w_local_get(&fi_b, 1); w_i32_const(&fi_b, 2); db_u8(&fi_b, 0x46u);
            db_u8(&fi_b, 0x04u); db_u8(&fi_b, 0x40u);
            w_local_get(&fi_b, 0); db_u8(&fi_b, 0x50u); /* i64.eqz */
            db_u8(&fi_b, 0x04u); db_u8(&fi_b, 0x40u);
            w_i32_const(&fi_b, (int32_t)rt.rt_false_addr); w_i32_const(&fi_b, 5);
            db_u8(&fi_b, 0x10u); w_uleb(&fi_b, rt.fn_fmt_str);
            db_u8(&fi_b, 0x0Fu);
            db_u8(&fi_b, 0x0Bu);
            w_i32_const(&fi_b, (int32_t)rt.rt_true_addr); w_i32_const(&fi_b, 4);
            db_u8(&fi_b, 0x10u); w_uleb(&fi_b, rt.fn_fmt_str);
            db_u8(&fi_b, 0x0Fu);
            db_u8(&fi_b, 0x0Bu);
            w_local_get(&fi_b, 0); w_local_set(&fi_b, 4);
            w_local_get(&fi_b, 1); w_i32_const(&fi_b, 1); db_u8(&fi_b, 0x46u);
            db_u8(&fi_b, 0x04u); db_u8(&fi_b, 0x40u);
            w_local_get(&fi_b, 0); w_i64_const(&fi_b, 0); db_u8(&fi_b, 0x53u); /* i64.lt_s */
            db_u8(&fi_b, 0x04u); db_u8(&fi_b, 0x40u);
            w_i32_const(&fi_b, 1); w_local_set(&fi_b, 2);
            w_i64_const(&fi_b, 0); w_local_get(&fi_b, 0); db_u8(&fi_b, 0x7Du); w_local_set(&fi_b, 4);
            db_u8(&fi_b, 0x0Bu); db_u8(&fi_b, 0x0Bu);
            w_i32_const(&fi_b, (int32_t)(rt.fmt_tmp_addr + 32u)); w_local_set(&fi_b, 3);
            w_local_get(&fi_b, 4); db_u8(&fi_b, 0x50u);
            db_u8(&fi_b, 0x04u); db_u8(&fi_b, 0x40u);
            w_local_get(&fi_b, 3); w_i32_const(&fi_b, 1); db_u8(&fi_b, 0x6Bu); w_local_set(&fi_b, 3);
            w_local_get(&fi_b, 3); w_i32_const(&fi_b, 48); db_u8(&fi_b, 0x3Au); w_uleb(&fi_b, 0); w_uleb(&fi_b, 0);
            db_u8(&fi_b, 0x05u); /* else */
            db_u8(&fi_b, 0x02u); db_u8(&fi_b, 0x40u);
            db_u8(&fi_b, 0x03u); db_u8(&fi_b, 0x40u);
            w_local_get(&fi_b, 4); db_u8(&fi_b, 0x50u);
            db_u8(&fi_b, 0x0Du); w_uleb(&fi_b, 1);
            w_local_get(&fi_b, 3); w_i32_const(&fi_b, 1); db_u8(&fi_b, 0x6Bu); w_local_set(&fi_b, 3);
            w_local_get(&fi_b, 3);
            w_local_get(&fi_b, 4); w_i64_const(&fi_b, 10); db_u8(&fi_b, 0x82u); /* i64.rem_u */
            db_u8(&fi_b, 0xA7u); /* i32.wrap_i64 */
            w_i32_const(&fi_b, 48); db_u8(&fi_b, 0x6Au);
            db_u8(&fi_b, 0x3Au); w_uleb(&fi_b, 0); w_uleb(&fi_b, 0);
            w_local_get(&fi_b, 4); w_i64_const(&fi_b, 10); db_u8(&fi_b, 0x80u); /* i64.div_u */
            w_local_set(&fi_b, 4);
            db_u8(&fi_b, 0x0Cu); w_uleb(&fi_b, 0);
            db_u8(&fi_b, 0x0Bu); db_u8(&fi_b, 0x0Bu);
            db_u8(&fi_b, 0x0Bu);
            w_local_get(&fi_b, 2);
            db_u8(&fi_b, 0x04u); db_u8(&fi_b, 0x40u);
            w_local_get(&fi_b, 3); w_i32_const(&fi_b, 1); db_u8(&fi_b, 0x6Bu); w_local_set(&fi_b, 3);
            w_local_get(&fi_b, 3); w_i32_const(&fi_b, 45); db_u8(&fi_b, 0x3Au); w_uleb(&fi_b, 0); w_uleb(&fi_b, 0);
            db_u8(&fi_b, 0x0Bu);
            w_local_get(&fi_b, 3);
            w_i32_const(&fi_b, (int32_t)(rt.fmt_tmp_addr + 32u)); w_local_get(&fi_b, 3); db_u8(&fi_b, 0x6Bu);
            db_u8(&fi_b, 0x10u); w_uleb(&fi_b, rt.fn_fmt_str);
            db_u8(&fi_b, 0x0Bu);
            w_uleb(&sec_code, fi_b.len); db_bytes(&sec_code, fi_b.data, fi_b.len);
            direct_bin_destroy(&fi_b);
        }

        if (rt.has_czi) {
            /* cz_czi_load() */
            DirectBin lb; memset(&lb, 0, sizeof(lb));
            w_uleb(&lb, 0);
            if (ul.load_fn_idx >= 0) {
                db_u8(&lb, 0x10u); w_uleb(&lb, imp_count + (uint32_t)ul.load_fn_idx);
            }
            db_u8(&lb, 0x0Bu);
            w_uleb(&sec_code, lb.len); db_bytes(&sec_code, lb.data, lb.len);
            direct_bin_destroy(&lb);

            /* cz_czi_event(wid:i32) */
            DirectBin eb; memset(&eb, 0, sizeof(eb));
            w_uleb(&eb, 0);
            for (uint32_t i = 0; i < ul.count; i++) {
                const DirectUiLeaf *lf = &ul.leaves[i];
                if (lf->event_fn_idx < 0 || lf->widget_id < 0) continue;
                w_local_get(&eb, 0);
                w_i32_const(&eb, lf->widget_id);
                db_u8(&eb, 0x46u); /* i32.eq */
                db_u8(&eb, 0x04u); db_u8(&eb, 0x40u);
                db_u8(&eb, 0x10u); w_uleb(&eb, imp_count + (uint32_t)lf->event_fn_idx);
                db_u8(&eb, 0x0Bu);
            }
            db_u8(&eb, 0x0Bu);
            w_uleb(&sec_code, eb.len); db_bytes(&sec_code, eb.data, eb.len);
            direct_bin_destroy(&eb);

            /* cz_czi_tick() */
            DirectBin tb; memset(&tb, 0, sizeof(tb));
            w_uleb(&tb, 0);
            if (ul.timer_fn_idx >= 0) {
                db_u8(&tb, 0x10u); w_uleb(&tb, imp_count + (uint32_t)ul.timer_fn_idx);
            }
            db_u8(&tb, 0x0Bu);
            w_uleb(&sec_code, tb.len); db_bytes(&sec_code, tb.data, tb.len);
            direct_bin_destroy(&tb);
        }
    }

    if (data_buf.len > 0) {
        w_uleb(&sec_data, 1); db_u8(&sec_data, 0x00u);
        w_i32_const(&sec_data, (int32_t)data_base); db_u8(&sec_data, 0x0Bu);
        w_uleb(&sec_data, data_buf.len);
        db_bytes(&sec_data, data_buf.data, data_buf.len);
    }

    if (ok) {
        db_bytes(out, "\x00" "asm\x01\x00\x00\x00", 8);
        w_section(out, 1u, &sec_type);
        w_section(out, 2u, &sec_imp);
        w_section(out, 3u, &sec_func);
        w_section(out, 5u, &sec_mem);
        w_section(out, 6u, &sec_glob);
        w_section(out, 7u, &sec_exp);
        w_section(out, 10u, &sec_code);
        w_section(out, 11u, &sec_data);
        if (out->oom) ok = false;
    }

    direct_bin_destroy(&sec_type); direct_bin_destroy(&sec_imp);
    direct_bin_destroy(&sec_func); direct_bin_destroy(&sec_mem);
    direct_bin_destroy(&sec_glob); direct_bin_destroy(&sec_exp);
    direct_bin_destroy(&sec_code); direct_bin_destroy(&sec_data);
    direct_bin_destroy(&data_buf);
    free(ul.leaves);
    free(ext_to_imp); free(str_offs); free(glob_offs);
    return ok;
}
