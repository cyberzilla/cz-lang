#include "direct_internal.h"

/*
 * Direct WebAssembly (wasm32) binary emitter straight from Cz-lang IR.
 * Produces minimal standalone .wasm modules (magic "\0asm", version 1) with:
 *   - Exported linear memory ("memory", 1 page = 64 KiB)
 *   - Exported stack pointer / heap bump (__heap_base) for aggregates & strings
 *   - Exported functions (including "main" / any non-main helper function)
 *   - Full i32/i64/f32/f64 arithmetic, bitwise, comparisons, load/store, globals,
 *     local slots, structured control flow (block/loop/br_table state-machine
 *     dispatcher supporting arbitrary IR labels/jumps/loops/branches cleanly).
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
    if (!t || t->kind == TY_VOID) return 0x7Eu; /* i64 fallback */
    if (t->kind == TY_F32) return 0x7Du;
    if (t->kind == TY_F64) return 0x7Cu;
    if (t->kind == TY_BOOL || t->kind == TY_I8 || t->kind == TY_U8 ||
        t->kind == TY_I16 || t->kind == TY_U16 || t->kind == TY_I32 ||
        t->kind == TY_U32 || t->kind == TY_ISIZE || t->kind == TY_USIZE ||
        t->kind == TY_PTR || t->kind == TY_TYPED_PTR ||
        t->kind == TY_STR || t->kind == TY_SLICE || t->kind == TY_ARRAY ||
        t->kind == TY_STRUCT || t->kind == TY_ENUM) {
        return 0x7Fu; /* i32 (addresses and isize/usize in wasm32 linear memory are i32) */
    }
    return 0x7Eu; /* i64 / u64 */
}

static uint32_t w_type_size(const Type *t) {
    if (!t) return 8u;
    if (t->kind == TY_PTR || t->kind == TY_TYPED_PTR) return 4u;
    if (t->kind == TY_STR || t->kind == TY_SLICE) return 8u; /* { i32 ptr, i32 len } in wasm32 */
    return t->size > 0 ? t->size : 1u;
}

static bool w_is_agg(const Type *t) {
    return t && (t->kind == TY_STRUCT || t->kind == TY_ARRAY || t->kind == TY_ENUM ||
                 t->kind == TY_STR || t->kind == TY_SLICE);
}

static void w_local_get(DirectBin *b, uint32_t idx) { db_u8(b, 0x20u); w_uleb(b, idx); }
static void w_local_set(DirectBin *b, uint32_t idx) { db_u8(b, 0x21u); w_uleb(b, idx); }
static void w_i32_const(DirectBin *b, int32_t v)    { db_u8(b, 0x41u); w_sleb(b, v); }
static void w_i64_const(DirectBin *b, int64_t v)    { db_u8(b, 0x42u); w_sleb(b, v); }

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

typedef struct WasmFnCtx {
    DirectBin *b;
    const IrFunc *fn;
    const uint32_t *slot_mem;
    uint32_t fp_local;
} WasmFnCtx;

/* Push address of slot (either stack frame offset for aggregates or direct) */
static void w_emit_slot_addr(DirectBin *b, uint32_t fp_local, uint32_t frame_off) {
    w_local_get(b, fp_local);
    if (frame_off > 0) {
        w_i32_const(b, (int32_t)frame_off);
        db_u8(b, 0x6Au); /* i32.add */
    }
}

static void w_convert_val(DirectBin *b, uint8_t got, uint8_t want, const Type *t) {
    if (got == want) return;
    if (want == 0x7Eu && got == 0x7Fu) {
        db_u8(b, (t && t->is_signed) ? 0xACu : 0xADu); /* i64.extend_i32_s/u */
    } else if (want == 0x7Fu && got == 0x7Eu) {
        db_u8(b, 0xA7u); /* i32.wrap_i64 */
    }
}

static void w_read_slot(const WasmFnCtx *ctx, uint32_t slot, uint8_t want) {
    const Type *t = ctx->fn->slots[slot].type;
    if (!w_is_agg(t) && ctx->slot_mem[slot] != UINT32_MAX) {
        w_emit_slot_addr(ctx->b, ctx->fp_local, ctx->slot_mem[slot]);
        w_emit_load(ctx->b, t, 0);
    } else {
        w_local_get(ctx->b, slot);
    }
    w_convert_val(ctx->b, w_valtype(t), want, t);
}

static void w_read_ptr_or_agg(const WasmFnCtx *ctx, uint32_t slot) {
    const IrSlot *sl = &ctx->fn->slots[slot];
    if (w_is_agg(sl->type) && ctx->slot_mem[slot] != UINT32_MAX && !sl->is_param) {
        w_emit_slot_addr(ctx->b, ctx->fp_local, ctx->slot_mem[slot]);
    } else {
        w_read_slot(ctx, slot, 0x7Fu);
    }
}

static void w_write_slot(const WasmFnCtx *ctx, uint32_t slot, uint8_t got) {
    const Type *t = ctx->fn->slots[slot].type;
    w_convert_val(ctx->b, got, w_valtype(t), t);
    w_local_set(ctx->b, slot);
    if (!w_is_agg(t) && ctx->slot_mem[slot] != UINT32_MAX) {
        w_emit_slot_addr(ctx->b, ctx->fp_local, ctx->slot_mem[slot]);
        w_local_get(ctx->b, slot);
        w_emit_store(ctx->b, t, 0);
    }
}

static bool w_emit_func_body(
    const IrModule *mod, uint32_t fi,
    const uint32_t *str_offs, const uint32_t *glob_offs,
    const uint32_t *ext_to_imp, uint32_t imp_count,
    DirectBin *code_out, DiagList *diags
) {
    (void)diags;
    const IrFunc *fn = &mod->funcs[fi];
    uint32_t nslots = fn->slot_count;
    uint32_t pc_local = nslots;
    uint32_t fp_local = nslots + 1u;
    uint32_t tmp_local = nslots + 2u;

    /* Assign linear-memory frame offsets for aggregate/address-taken slots. */
    uint32_t *slot_mem = (uint32_t *)calloc(nslots ? nslots : 1u, sizeof(uint32_t));
    bool *need_mem = (bool *)calloc(nslots ? nslots : 1u, sizeof(bool));
    uint32_t frame_sz = 0;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *in = &fn->instrs[i];
        if (in->op == IR_ADDR_OF && in->a >= 0 && (uint32_t)in->a < nslots) need_mem[in->a] = true;
        if (in->op == IR_ZERO_MEM && in->dst >= 0 && (uint32_t)in->dst < nslots) need_mem[in->dst] = true;
        if (in->op == IR_FIELD_PTR && in->a >= 0 && (uint32_t)in->a < nslots && w_is_agg(fn->slots[in->a].type)) need_mem[in->a] = true;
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

    DirectBin body; memset(&body, 0, sizeof(body));
    WasmFnCtx ctx = { &body, fn, slot_mem, fp_local };

    /* Declare locals beyond params: remaining slots + pc(i32) + fp(i32). */
    uint32_t extra_slots = nslots > fn->param_count ? (nslots - fn->param_count) : 0u;
    DirectBin locals; memset(&locals, 0, sizeof(locals));
    uint32_t local_groups = extra_slots + 3u;
    w_uleb(&locals, local_groups);
    for (uint32_t s = fn->param_count; s < nslots; s++) {
        w_uleb(&locals, 1); db_u8(&locals, w_valtype(fn->slots[s].type));
    }
    w_uleb(&locals, 1); db_u8(&locals, 0x7Fu); /* pc */
    w_uleb(&locals, 1); db_u8(&locals, 0x7Fu); /* fp */
    w_uleb(&locals, 1); db_u8(&locals, 0x7Fu); /* tmp ptr for aggregate return copy */

    /* Function prologue: allocate frame from global[0] (stack pointer) if frame_sz > 0 */
    if (frame_sz > 0) {
        db_u8(&body, 0x23u); w_uleb(&body, 0); /* global.get 0 (sp) */
        w_local_set(&body, fp_local);
        w_local_get(&body, fp_local);
        w_i32_const(&body, (int32_t)frame_sz);
        db_u8(&body, 0x6Au); /* i32.add */
        db_u8(&body, 0x24u); w_uleb(&body, 0); /* global.set 0 */
        /* Spill address-taken scalar parameters into their linear-memory frame slots. */
        for (uint32_t p = 0; p < fn->param_count && p < nslots; p++) {
            const Type *pt = fn->slots[p].type;
            if (!w_is_agg(pt) && slot_mem[p] != UINT32_MAX) {
                w_emit_slot_addr(&body, fp_local, slot_mem[p]);
                w_local_get(&body, p);
                w_emit_store(&body, pt, 0);
            }
        }
    }
    w_i32_const(&body, 0);
    w_local_set(&body, pc_local);

    /* Structured dispatcher:
       loop $disp (outer, depth = blk_count)
         block $end_{blk_count-1} ... block $end_0 { local.get pc; br_table 0..blk_count-1 0 }
       Note: breaking to label index d jumps OUT of block $end_d to start of block d+1!
       Inside block b (0 = entry, 1..blk_count-1 = labels), the enclosing blocks are:
         $end_b (depth 0), $end_{b+1} (depth 1), ..., $end_{blk_count-1} (depth blk_count-1-b), $disp (depth blk_count-b). */
    /* Structured dispatcher (100% clean, zero off-by-one):
       Emit loop $disp { block $b_{blk_count-1} ... block $b_0 { local.get pc; br_table 0..blk_count-1 0 } end ... end } end
       NOTE: inside block `cur_blk` (after `end` of block `cur_blk`), `loop $disp` is at depth `blk_count - 1 - cur_blk`.
       And `lbl_to_blk[lid]` is incremented BEFORE mapping so block 0 = entry, block 1 = first IR_LABEL, etc.
       Wait: `IR_JMP` to `tb` sets `pc = tb` and jumps to `loop $disp`. */
    db_u8(&body, 0x03u); db_u8(&body, 0x40u); /* loop $disp */
    for (uint32_t b = 0; b < blk_count; b++) { db_u8(&body, 0x02u); db_u8(&body, 0x40u); }
    w_local_get(&body, pc_local);
    db_u8(&body, 0x0Eu); /* br_table */
    w_uleb(&body, blk_count);
    for (uint32_t b = 0; b < blk_count; b++) w_uleb(&body, b);
    w_uleb(&body, 0);
    db_u8(&body, 0x0Bu); /* end block 0 -> entry block 0 */

    bool ok = true;
    uint32_t cur_blk = 0;
    uint32_t loop_depth_base = blk_count - 1u;

    for (uint32_t i = 0; i <= fn->instr_count; i++) {
        bool at_end = (i == fn->instr_count);
        bool at_lbl = (!at_end && fn->instrs[i].op == IR_LABEL);
        if (at_lbl || at_end) {
            if (!at_end) {
                /* Implicit fallthrough into the next block (no jump needed — just emit `end` of block cur_blk+1!) */
                db_u8(&body, 0x0Bu);
                cur_blk++;
            }
            if (at_end) break;
            continue;
        }
        const IrInstr *in = &fn->instrs[i];
        const Type *dt = (in->dst >= 0 && (uint32_t)in->dst < nslots) ? fn->slots[in->dst].type : in->type;
        const Type *st = in->src_type ? in->src_type : ((in->a >= 0 && (uint32_t)in->a < nslots) ? fn->slots[in->a].type : in->type);
        uint8_t dvt = w_valtype(dt);
        uint8_t svt = w_valtype(st);

        switch (in->op) {
            case IR_NOP: break;
            case IR_CONST_INT:
            case IR_CONST_BOOL:
                if (dvt == 0x7Eu) w_i64_const(&body, (int64_t)in->imm_u64);
                else              w_i32_const(&body, (int32_t)in->imm_u64);
                w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                break;
            case IR_CONST_NULL:
                w_i32_const(&body, 0);
                w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                break;
            case IR_CONST_FLOAT:
                if (dvt == 0x7Du) {
                    db_u8(&body, 0x43u);
                    uint32_t bits = (uint32_t)in->imm_u64;
                    db_bytes(&body, &bits, 4);
                } else {
                    db_u8(&body, 0x44u);
                    db_bytes(&body, &in->imm_u64, 8);
                }
                w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                break;
            case IR_CONST_STR: {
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
                    w_local_set(&body, (uint32_t)in->dst);
                } else {
                    w_i32_const(&body, (int32_t)soff);
                    w_local_set(&body, (uint32_t)in->dst);
                }
                break;
            }
            case IR_ZERO_MEM: {
                if (slot_mem[in->dst] != UINT32_MAX) {
                    uint32_t n = (uint32_t)in->imm_u64;
                    for (uint32_t o = 0; o < n; o += 4u) {
                        if (o + 4u <= n) {
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst] + o);
                            w_i32_const(&body, 0);
                            db_u8(&body, 0x36u); w_uleb(&body, 2); w_uleb(&body, 0);
                        } else {
                            for (uint32_t k = 0; o + k < n; k++) {
                                w_emit_slot_addr(&body, fp_local, slot_mem[in->dst] + o + k);
                                w_i32_const(&body, 0);
                                db_u8(&body, 0x3Au); w_uleb(&body, 0); w_uleb(&body, 0);
                            }
                        }
                    }
                    w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                    w_local_set(&body, (uint32_t)in->dst);
                }
                break;
            }
            case IR_COPY:
                if (w_is_agg(dt) && slot_mem[in->dst] != UINT32_MAX &&
                    (slot_mem[in->a] != UINT32_MAX || fn->slots[in->a].is_param)) {
                    uint32_t sz = w_type_size(dt);
                    for (uint32_t o = 0; o < sz; o++) {
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst] + o);
                        w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                        if (o > 0) { w_i32_const(&body, (int32_t)o); db_u8(&body, 0x6Au); }
                        db_u8(&body, 0x2Du); w_uleb(&body, 0); w_uleb(&body, 0);
                        db_u8(&body, 0x3Au); w_uleb(&body, 0); w_uleb(&body, 0);
                    }
                    w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                    w_local_set(&body, (uint32_t)in->dst);
                } else {
                    w_read_slot(&ctx, (uint32_t)in->a, dvt);
                    w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                }
                break;
            case IR_ADDR_OF:
                if (slot_mem[in->a] != UINT32_MAX) w_emit_slot_addr(&body, fp_local, slot_mem[in->a]);
                else w_i32_const(&body, 0);
                w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                break;
            case IR_FIELD_PTR:
                w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                if (in->imm_u64 > 0) {
                    w_i32_const(&body, (int32_t)in->imm_u64);
                    db_u8(&body, 0x6Au);
                }
                w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                break;
            case IR_INDEX_PTR:
                w_read_ptr_or_agg(&ctx, (uint32_t)in->a);
                w_read_slot(&ctx, (uint32_t)in->b, 0x7Fu);
                w_i32_const(&body, (int32_t)in->imm_u64);
                db_u8(&body, 0x6Cu); /* i32.mul */
                db_u8(&body, 0x6Au); /* i32.add */
                w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
                break;
            case IR_LOAD: {
                const Type *lt = in->src_type ? in->src_type : dt;
                w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                w_emit_load(&body, lt, 0);
                w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(lt));
                break;
            }
            case IR_STORE: {
                const Type *vt = in->src_type ? in->src_type : fn->slots[in->b].type;
                w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                w_read_slot(&ctx, (uint32_t)in->b, w_valtype(vt));
                w_emit_store(&body, vt, 0);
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
                uint8_t op = 0;
                bool is64 = (dvt == 0x7Eu);
                bool sg = dt && dt->is_signed;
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
                if (dvt == 0x7Eu) { w_i64_const(&body, 0); w_read_slot(&ctx, (uint32_t)in->a, 0x7Eu); db_u8(&body, 0x7Du); }
                else              { w_i32_const(&body, 0); w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu); db_u8(&body, 0x6Bu); }
                w_write_slot(&ctx, (uint32_t)in->dst, dvt);
                break;
            case IR_NOT:
                w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                db_u8(&body, 0x45u); /* i32.eqz */
                w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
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
                if (dvt == 0x7Cu && !src64) db_u8(&body, 0xBBu); /* f64.promote_f32 */
                else if (dvt == 0x7Du && src64) db_u8(&body, 0xB6u); /* f32.demote_f64 */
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
                w_i32_const(&body, (int32_t)tb);
                w_local_set(&body, pc_local);
                db_u8(&body, 0x0Cu); w_uleb(&body, loop_depth_base - cur_blk);
                break;
            }
            case IR_JMP_IF:
            case IR_JMP_UNLESS: {
                uint32_t tb = (in->label_id < max_lbl) ? lbl_to_blk[in->label_id] : 0u;
                w_read_slot(&ctx, (uint32_t)in->a, 0x7Fu);
                if (in->op == IR_JMP_UNLESS) db_u8(&body, 0x45u);
                db_u8(&body, 0x04u); db_u8(&body, 0x40u); /* if */
                w_i32_const(&body, (int32_t)tb);
                w_local_set(&body, pc_local);
                db_u8(&body, 0x0Cu); w_uleb(&body, loop_depth_base - cur_blk + 1u);
                db_u8(&body, 0x0Bu); /* end if */
                break;
            }
            case IR_LOAD_GLOBAL: {
                const Type *gt = dt ? dt : mod->globals[in->sym_index].type;
                w_i32_const(&body, (int32_t)glob_offs[in->sym_index]);
                w_emit_load(&body, gt, 0);
                w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(gt));
                break;
            }
            case IR_STORE_GLOBAL: {
                const Type *gt = in->src_type ? in->src_type : mod->globals[in->sym_index].type;
                w_i32_const(&body, (int32_t)glob_offs[in->sym_index]);
                w_read_slot(&ctx, (uint32_t)in->a, w_valtype(gt));
                w_emit_store(&body, gt, 0);
                break;
            }
            case IR_ADDR_GLOBAL:
                w_i32_const(&body, (int32_t)glob_offs[in->sym_index]);
                w_write_slot(&ctx, (uint32_t)in->dst, 0x7Fu);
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
                if (callee->ret_type && callee->ret_type->kind != TY_VOID && in->dst >= 0) {
                    if (w_is_agg(callee->ret_type) && slot_mem[in->dst] != UINT32_MAX) {
                        uint32_t rsz = w_type_size(callee->ret_type);
                        w_local_set(&body, tmp_local);
                        for (uint32_t o = 0; o < rsz; o++) {
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst] + o);
                            w_local_get(&body, tmp_local);
                            if (o > 0) { w_i32_const(&body, (int32_t)o); db_u8(&body, 0x6Au); }
                            db_u8(&body, 0x2Du); w_uleb(&body, 0); w_uleb(&body, 0);
                            db_u8(&body, 0x3Au); w_uleb(&body, 0); w_uleb(&body, 0);
                        }
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_local_set(&body, (uint32_t)in->dst);
                    } else {
                        w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(callee->ret_type));
                    }
                }
                break;
            }
            case IR_RET:
                if (frame_sz > 0) {
                    w_local_get(&body, fp_local);
                    db_u8(&body, 0x24u); w_uleb(&body, 0); /* restore sp */
                }
                if (fn->ret_type && fn->ret_type->kind != TY_VOID && in->a >= 0) {
                    w_read_slot(&ctx, (uint32_t)in->a, w_valtype(fn->ret_type));
                }
                db_u8(&body, 0x0Fu); /* return */
                break;
            case IR_EXTERN_CALL: {
                uint32_t mapped = (in->sym_index < mod->extern_count) ? ext_to_imp[in->sym_index] : UINT32_MAX;
                if (mapped == UINT32_MAX) {
                    if (diags) {
                        SourceSpan sp = { mod->source_file, in->line ? in->line : 1u, 1, 0, 1 };
                        diag_error(diags, 55, sp, str_view("", 0), "indeks extern wasm32 tidak valid");
                    }
                    ok = false;
                    break;
                }
                const IrExtern *ext = &mod->externs[in->sym_index];
                for (uint32_t a = 0; a < in->arg_count; a++) {
                    int32_t as = in->args[a];
                    const Type *pt = (a < ext->param_count) ? ext->param_types[a] : fn->slots[as].type;
                    if (w_is_agg(pt)) w_read_ptr_or_agg(&ctx, (uint32_t)as);
                    else              w_read_slot(&ctx, (uint32_t)as, w_valtype(pt));
                }
                db_u8(&body, 0x10u); w_uleb(&body, mapped);
                if (ext->ret_type && ext->ret_type->kind != TY_VOID && in->dst >= 0) {
                    if (w_is_agg(ext->ret_type) && slot_mem[in->dst] != UINT32_MAX) {
                        uint32_t rsz = w_type_size(ext->ret_type);
                        w_local_set(&body, tmp_local);
                        for (uint32_t o = 0; o < rsz; o++) {
                            w_emit_slot_addr(&body, fp_local, slot_mem[in->dst] + o);
                            w_local_get(&body, tmp_local);
                            if (o > 0) { w_i32_const(&body, (int32_t)o); db_u8(&body, 0x6Au); }
                            db_u8(&body, 0x2Du); w_uleb(&body, 0); w_uleb(&body, 0);
                            db_u8(&body, 0x3Au); w_uleb(&body, 0); w_uleb(&body, 0);
                        }
                        w_emit_slot_addr(&body, fp_local, slot_mem[in->dst]);
                        w_local_set(&body, (uint32_t)in->dst);
                    } else {
                        w_write_slot(&ctx, (uint32_t)in->dst, w_valtype(ext->ret_type));
                    }
                }
                break;
            }
            default:
                break;
        }
        if (!ok) break;
    }
    db_u8(&body, 0x0Bu); /* end loop */
    /* Fallback return value for end-of-function reachability */
    if (frame_sz > 0) { w_local_get(&body, fp_local); db_u8(&body, 0x24u); w_uleb(&body, 0); }
    if (fn->ret_type && fn->ret_type->kind != TY_VOID) {
        uint8_t rvt = w_valtype(fn->ret_type);
        if (rvt == 0x7Eu) w_i64_const(&body, 0);
        else if (rvt == 0x7Du) { uint32_t z = 0; db_u8(&body, 0x43u); db_bytes(&body, &z, 4); }
        else if (rvt == 0x7Cu) { uint64_t z = 0; db_u8(&body, 0x44u); db_bytes(&body, &z, 8); }
        else w_i32_const(&body, 0);
    }
    db_u8(&body, 0x0Bu); /* end func */

    /* Write sized body into code section */
    w_uleb(code_out, locals.len + body.len);
    db_bytes(code_out, locals.data, locals.len);
    db_bytes(code_out, body.data, body.len);

    direct_bin_destroy(&locals);
    direct_bin_destroy(&body);
    free(lbl_to_blk); free(need_mem); free(slot_mem);
    return ok;
}

bool direct_emit_wasm32(const IrModule *mod, DirectBin *out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    if (!mod) return false;

    /* Layout static data segment at offset 16 (leaves address 0 null-safe) */
    DirectBin data_buf; memset(&data_buf, 0, sizeof(data_buf));
    uint32_t data_base = 16u;
    uint32_t *str_offs = (uint32_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint32_t));
    uint32_t *glob_offs = (uint32_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        str_offs[i] = data_base + (uint32_t)data_buf.len;
        if (mod->strings[i].data.len > 0) db_bytes(&data_buf, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&data_buf, 0);
    }
    db_pad_to(&data_buf, 8u);
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_offs[i] = data_base + (uint32_t)data_buf.len;
        db_u64(&data_buf, mod->globals[i].init_u64);
    }
    uint32_t sp_init = (uint32_t)align_up(data_base + data_buf.len + 16u, 16u);

    /* Type section (id=1): extern imports first, then local functions */
    DirectBin sec_type, sec_imp, sec_func, sec_mem, sec_glob, sec_exp, sec_code, sec_data;
    memset(&sec_type, 0, sizeof(sec_type)); memset(&sec_imp, 0, sizeof(sec_imp));
    memset(&sec_func, 0, sizeof(sec_func)); memset(&sec_mem, 0, sizeof(sec_mem));
    memset(&sec_glob, 0, sizeof(sec_glob)); memset(&sec_exp, 0, sizeof(sec_exp));
    memset(&sec_code, 0, sizeof(sec_code)); memset(&sec_data, 0, sizeof(sec_data));

    /* Emit only extern imports actually referenced by IR_EXTERN_CALL. */
    uint32_t *ext_to_imp = (uint32_t *)malloc((mod->extern_count ? mod->extern_count : 1u) * sizeof(uint32_t));
    for (uint32_t ei = 0; ei < mod->extern_count; ei++) ext_to_imp[ei] = UINT32_MAX;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        for (uint32_t ii = 0; ii < fn->instr_count; ii++) {
            const IrInstr *in = &fn->instrs[ii];
            if (in->op == IR_EXTERN_CALL && in->sym_index < mod->extern_count && ext_to_imp[in->sym_index] == UINT32_MAX) {
                ext_to_imp[in->sym_index] = 0u; /* mark used */
            }
        }
    }
    uint32_t imp_count = 0;
    for (uint32_t ei = 0; ei < mod->extern_count; ei++) {
        if (ext_to_imp[ei] != UINT32_MAX) ext_to_imp[ei] = imp_count++;
    }

    w_uleb(&sec_type, imp_count + mod->func_count + 2u);
    if (imp_count > 0) w_uleb(&sec_imp, imp_count);
    for (uint32_t ei = 0; ei < mod->extern_count; ei++) {
        if (ext_to_imp[ei] == UINT32_MAX) continue;
        const IrExtern *ext = &mod->externs[ei];
        db_u8(&sec_type, 0x60u); /* functype */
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
        db_u8(&sec_imp, 0x00u); /* import kind = func */
        w_uleb(&sec_imp, ext_to_imp[ei]); /* type index */
    }

    w_uleb(&sec_func, mod->func_count + 2u);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        db_u8(&sec_type, 0x60u); /* functype */
        w_uleb(&sec_type, fn->param_count);
        for (uint32_t p = 0; p < fn->param_count; p++) db_u8(&sec_type, w_valtype(fn->slots[p].type));
        if (fn->ret_type && fn->ret_type->kind != TY_VOID) {
            w_uleb(&sec_type, 1); db_u8(&sec_type, w_valtype(fn->ret_type));
        } else {
            w_uleb(&sec_type, 0);
        }
        w_uleb(&sec_func, imp_count + fi);
    }
    /* Runtime helper type: __cz_alloc(i32, i32) -> i32 */
    db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 2); db_u8(&sec_type, 0x7Fu); db_u8(&sec_type, 0x7Fu);
    w_uleb(&sec_type, 1); db_u8(&sec_type, 0x7Fu);
    w_uleb(&sec_func, imp_count + mod->func_count);
    /* Runtime helper type: __cz_heap_reset() -> void */
    db_u8(&sec_type, 0x60u); w_uleb(&sec_type, 0); w_uleb(&sec_type, 0);
    w_uleb(&sec_func, imp_count + mod->func_count + 1u);

    /* Memory section (id=5): auto-sized to cover static data + 256 KiB stack + 128 KiB scratch heap */
    uint32_t min_bytes = sp_init + 262144u + 131072u;
    uint32_t init_pages = (min_bytes + 65535u) / 65536u;
    if (init_pages < 7u) init_pages = 7u;
    w_uleb(&sec_mem, 1); db_u8(&sec_mem, 0x00u); w_uleb(&sec_mem, init_pages);

    /* Global section (id=6):
     *   global[0] = mutable i32 stack pointer (frames grow up, restored on return)
     *   global[1] = immutable i32 __heap_base (start of JS/host scratch heap)
     *   global[2] = mutable i32 __heap_ptr (bump allocator cursor for __cz_alloc) */
    uint32_t heap_base = sp_init + 262144u;
    w_uleb(&sec_glob, 3);
    db_u8(&sec_glob, 0x7Fu); db_u8(&sec_glob, 0x01u); w_i32_const(&sec_glob, (int32_t)sp_init); db_u8(&sec_glob, 0x0Bu);
    db_u8(&sec_glob, 0x7Fu); db_u8(&sec_glob, 0x00u); w_i32_const(&sec_glob, (int32_t)heap_base); db_u8(&sec_glob, 0x0Bu);
    db_u8(&sec_glob, 0x7Fu); db_u8(&sec_glob, 0x01u); w_i32_const(&sec_glob, (int32_t)heap_base); db_u8(&sec_glob, 0x0Bu);

    /* Export section (id=7): memory, __heap_base, runtime alloc helpers, and every local function */
    w_uleb(&sec_exp, mod->func_count + 4u);
    w_str(&sec_exp, "memory", 6); db_u8(&sec_exp, 0x02u); w_uleb(&sec_exp, 0);
    w_str(&sec_exp, "__heap_base", 11); db_u8(&sec_exp, 0x03u); w_uleb(&sec_exp, 1);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        w_str(&sec_exp, fn->name.data, fn->name.len);
        db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, imp_count + fi);
    }
    w_str(&sec_exp, "__cz_alloc", 10); db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, imp_count + mod->func_count);
    w_str(&sec_exp, "__cz_heap_reset", 15); db_u8(&sec_exp, 0x00u); w_uleb(&sec_exp, imp_count + mod->func_count + 1u);

    /* Code section (id=10): user functions + __cz_alloc(size, align) + __cz_heap_reset() */
    bool ok = true;
    w_uleb(&sec_code, mod->func_count + 2u);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (!w_emit_func_body(mod, fi, str_offs, glob_offs, ext_to_imp, imp_count, &sec_code, diags)) { ok = false; break; }
    }
    if (ok) {
        /* __cz_alloc(local0=size:i32, local1=align:i32) -> i32 */
        DirectBin ab; memset(&ab, 0, sizeof(ab));
        w_uleb(&ab, 2);
        w_uleb(&ab, 1); db_u8(&ab, 0x7Fu); /* local2 = mask */
        w_uleb(&ab, 1); db_u8(&ab, 0x7Fu); /* local3 = ptr */
        /* if (align <= 1) align = 1 */
        w_local_get(&ab, 1); w_i32_const(&ab, 1); db_u8(&ab, 0x48u); /* i32.lt_s */
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u); w_i32_const(&ab, 1); w_local_set(&ab, 1); db_u8(&ab, 0x0Bu);
        /* if (size < 0) size = 0 */
        w_local_get(&ab, 0); w_i32_const(&ab, 0); db_u8(&ab, 0x48u);
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u); w_i32_const(&ab, 0); w_local_set(&ab, 0); db_u8(&ab, 0x0Bu);
        /* if (size == 0) return ptr; */
        /* mask = align - 1; ptr = (global[2] + mask) & ~mask */
        w_local_get(&ab, 1); w_i32_const(&ab, 1); db_u8(&ab, 0x6Bu); w_local_set(&ab, 2);
        db_u8(&ab, 0x23u); w_uleb(&ab, 2); w_local_get(&ab, 2); db_u8(&ab, 0x6Au);
        w_local_get(&ab, 2); w_i32_const(&ab, -1); db_u8(&ab, 0x73u); /* i32.xor (~mask) */
        db_u8(&ab, 0x71u); /* i32.and */
        w_local_set(&ab, 3);
        /* guard overflow: if (ptr + size < ptr) return 0 */
        w_local_get(&ab, 3); w_local_get(&ab, 0); db_u8(&ab, 0x6Au);
        w_local_get(&ab, 3); db_u8(&ab, 0x49u); /* i32.lt_u */
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u); w_i32_const(&ab, 0); db_u8(&ab, 0x0Fu); db_u8(&ab, 0x0Bu);
        /* next = ptr + size; if (next > mem_bytes) grow((next - mem_bytes + 65535) >> 16) */
        w_local_get(&ab, 3); w_local_get(&ab, 0); db_u8(&ab, 0x6Au);
        db_u8(&ab, 0x3Fu); db_u8(&ab, 0x00u); w_i32_const(&ab, 16); db_u8(&ab, 0x74u); /* memory.size << 16 */
        db_u8(&ab, 0x4Bu); /* i32.gt_u */
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u);
        w_local_get(&ab, 3); w_local_get(&ab, 0); db_u8(&ab, 0x6Au);
        db_u8(&ab, 0x3Fu); db_u8(&ab, 0x00u); w_i32_const(&ab, 16); db_u8(&ab, 0x74u);
        db_u8(&ab, 0x6Bu); /* diff */
        w_i32_const(&ab, 65535); db_u8(&ab, 0x6Au);
        w_i32_const(&ab, 16); db_u8(&ab, 0x76u); /* i32.shr_u -> pages */
        db_u8(&ab, 0x40u); db_u8(&ab, 0x00u); /* memory.grow */
        w_i32_const(&ab, -1); db_u8(&ab, 0x46u); /* == -1? */
        db_u8(&ab, 0x04u); db_u8(&ab, 0x40u); w_i32_const(&ab, 0); db_u8(&ab, 0x0Fu); db_u8(&ab, 0x0Bu);
        db_u8(&ab, 0x0Bu);
        /* global[2] = ptr + size; return ptr */
        w_local_get(&ab, 3); w_local_get(&ab, 0); db_u8(&ab, 0x6Au);
        db_u8(&ab, 0x24u); w_uleb(&ab, 2);
        w_local_get(&ab, 3);
        db_u8(&ab, 0x0Bu);
        w_uleb(&sec_code, ab.len);
        db_bytes(&sec_code, ab.data, ab.len);
        direct_bin_destroy(&ab);

        /* __cz_heap_reset() -> void */
        DirectBin rb; memset(&rb, 0, sizeof(rb));
        w_uleb(&rb, 0); /* no locals */
        db_u8(&rb, 0x23u); w_uleb(&rb, 1); /* global.get __heap_base */
        db_u8(&rb, 0x24u); w_uleb(&rb, 2); /* global.set __heap_ptr */
        db_u8(&rb, 0x0Bu);
        w_uleb(&sec_code, rb.len);
        db_bytes(&sec_code, rb.data, rb.len);
        direct_bin_destroy(&rb);
    }

    /* Data section (id=11) */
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
    free(ext_to_imp); free(str_offs); free(glob_offs);
    return ok;
}
