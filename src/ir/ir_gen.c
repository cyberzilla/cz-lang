#include "ir_gen.h"

#include <stdlib.h>
#include <string.h>

typedef struct LoopTargets {
    uint32_t break_label;
    uint32_t continue_label;
    uint32_t defer_scope;
} LoopTargets;

typedef struct DeferEntry {
    const Stmt *body;
    uint32_t scope_depth;
} DeferEntry;

typedef struct IrGenCtx {
    IrModule *mod;
    const SemaResult *sema;
    StrView source_text;
    DiagList *diags;
    IrFunc *cur_fn;
    const Stmt *cur_fn_body;
    int32_t *sym_to_slot;
    int32_t *sym_ro_str_id;
    int32_t *sym_to_global;
    uint32_t *sym_to_fn;
    uint32_t *sym_to_ext;
    LoopTargets *loops;
    uint32_t loop_count;
    uint32_t loop_cap;
    DeferEntry *defers;
    uint32_t defer_count;
    uint32_t defer_cap;
    uint32_t scope_depth;
    bool safe_mode;
    bool failed;
} IrGenCtx;

const char *ir_op_name(IrOp op) {
    switch (op) {
        case IR_NOP:            return "NOP";
        case IR_CONST_INT:      return "CONST_INT";
        case IR_CONST_FLOAT:    return "CONST_FLOAT";
        case IR_CONST_BOOL:     return "CONST_BOOL";
        case IR_CONST_NULL:     return "CONST_NULL";
        case IR_CONST_STR:      return "CONST_STR";
        case IR_ZERO_MEM:       return "ZERO_MEM";
        case IR_COPY:           return "COPY";
        case IR_ADDR_OF:        return "ADDR_OF";
        case IR_FIELD_PTR:      return "FIELD_PTR";
        case IR_INDEX_PTR:      return "INDEX_PTR";
        case IR_LOAD:           return "LOAD";
        case IR_STORE:          return "STORE";
        case IR_STR_PTR:        return "STR_PTR";
        case IR_STR_LEN:        return "STR_LEN";
        case IR_CAST:           return "CAST";
        case IR_ITOF:           return "ITOF";
        case IR_FTOI:           return "FTOI";
        case IR_FCAST:          return "FCAST";
        case IR_ADD:            return "ADD";
        case IR_SUB:            return "SUB";
        case IR_MUL:            return "MUL";
        case IR_DIV:            return "DIV";
        case IR_MOD:            return "MOD";
        case IR_NEG:            return "NEG";
        case IR_AND:            return "AND";
        case IR_OR:             return "OR";
        case IR_XOR:            return "XOR";
        case IR_NOT:            return "NOT";
        case IR_SHL:            return "SHL";
        case IR_SHR:            return "SHR";
        case IR_FADD:           return "FADD";
        case IR_FSUB:           return "FSUB";
        case IR_FMUL:           return "FMUL";
        case IR_FDIV:           return "FDIV";
        case IR_FNEG:           return "FNEG";
        case IR_CMP_EQ:         return "CMP_EQ";
        case IR_CMP_NE:         return "CMP_NE";
        case IR_CMP_LT:         return "CMP_LT";
        case IR_CMP_LE:         return "CMP_LE";
        case IR_CMP_GT:         return "CMP_GT";
        case IR_CMP_GE:         return "CMP_GE";
        case IR_FCMP_EQ:        return "FCMP_EQ";
        case IR_FCMP_NE:        return "FCMP_NE";
        case IR_FCMP_LT:        return "FCMP_LT";
        case IR_FCMP_LE:        return "FCMP_LE";
        case IR_FCMP_GT:        return "FCMP_GT";
        case IR_FCMP_GE:        return "FCMP_GE";
        case IR_LABEL:          return "LABEL";
        case IR_JMP:            return "JMP";
        case IR_JMP_IF:         return "JMP_IF";
        case IR_JMP_UNLESS:     return "JMP_UNLESS";
        case IR_CALL:           return "CALL";
        case IR_CALL_IND:       return "CALL_IND";
        case IR_EXTERN_CALL:    return "EXTERN_CALL";
        case IR_RET:            return "RET";
        case IR_LOAD_GLOBAL:    return "LOAD_GLOBAL";
        case IR_STORE_GLOBAL:   return "STORE_GLOBAL";
        case IR_ADDR_GLOBAL:    return "ADDR_GLOBAL";
        case IR_UI_SET_TEXT:    return "UI_SET_TEXT";
        case IR_UI_GET_TEXT:    return "UI_GET_TEXT";
        case IR_UI_SET_VALUE:   return "UI_SET_VALUE";
        case IR_UI_GET_VALUE:   return "UI_GET_VALUE";
        case IR_UI_MARK_DIRTY:  return "UI_MARK_DIRTY";
        case IR_ASM:            return "ASM";
        case IR_ATOMIC_LOAD:    return "ATOMIC_LOAD";
        case IR_ATOMIC_STORE:   return "ATOMIC_STORE";
        case IR_ATOMIC_CAS:     return "ATOMIC_CAS";
        case IR_ATOMIC_FAA:     return "ATOMIC_FAA";
        case IR_FENCE:          return "FENCE";
        case IR_ADDR_FN:        return "ADDR_FN";
        case IR_TRAP:           return "TRAP";
        case IR_SIMD_DOT_F32:      return "SIMD_DOT_F32";
        case IR_SIMD_DOT_F64:      return "SIMD_DOT_F64";
        case IR_SIMD_BLEND_PREMUL: return "SIMD_BLEND_PREMUL";
        case IR_FMT_BEGIN:      return "FMT_BEGIN";
        case IR_FMT_APPEND_STR: return "FMT_APPEND_STR";
        case IR_FMT_APPEND_INT: return "FMT_APPEND_INT";
        case IR_FMT_FINISH:     return "FMT_FINISH";
    }
    return "UNKNOWN";
}

void ir_module_destroy(IrModule *mod) {
    if (!mod) return;
    for (uint32_t i = 0; i < mod->func_count; i++) {
        free(mod->funcs[i].slots);
        free(mod->funcs[i].instrs);
    }
    free(mod->funcs);
    free(mod->globals);
    free(mod->externs);
    free(mod->strings);
    memset(mod, 0, sizeof(*mod));
    mod->main_func_index = -1;
}

void ir_dump(const IrModule *mod, StrBuf *out) {
    if (!mod || !out) return;
    for (uint32_t i = 0; i < mod->string_count; i++) {
        strbuf_push_fmt(out, "str #%u len=%zu\n", mod->strings[i].id, mod->strings[i].data.len);
    }
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        const IrExtern *ex = &mod->externs[i];
        strbuf_push_fmt(out, "extern #%u \"%.*s\"::%.*s\n",
                        i, (int)ex->lib_name.len, ex->lib_name.data,
                        (int)ex->sym_name.len, ex->sym_name.data);
    }
    for (uint32_t f = 0; f < mod->func_count; f++) {
        const IrFunc *fn = &mod->funcs[f];
        strbuf_push_fmt(out, "fn %.*s (slots=%u, params=%u):\n",
                        (int)fn->name.len, fn->name.data, fn->slot_count, fn->param_count);
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            if (ins->op == IR_LABEL) { strbuf_push_fmt(out, "L%u:\n", ins->label_id); continue; }
            strbuf_push_fmt(out, "  %s", ir_op_name(ins->op));
            if (ins->dst >= 0) strbuf_push_fmt(out, " t%d", ins->dst);
            if (ins->a >= 0)   strbuf_push_fmt(out, " t%d", ins->a);
            if (ins->b >= 0)   strbuf_push_fmt(out, " t%d", ins->b);
            if (ins->op == IR_CONST_INT || ins->op == IR_CONST_BOOL ||
                ins->op == IR_FIELD_PTR || ins->op == IR_INDEX_PTR || ins->op == IR_ZERO_MEM) {
                strbuf_push_fmt(out, " %llu", (unsigned long long)ins->imm_u64);
            } else if (ins->op == IR_CONST_STR) {
                strbuf_push_fmt(out, " str#%u", ins->str_id);
            } else if (ins->op == IR_JMP || ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) {
                strbuf_push_fmt(out, " -> L%u", ins->label_id);
            } else if (ins->op == IR_CALL) {
                strbuf_push_fmt(out, " fn#%u(%u args)", ins->sym_index, ins->arg_count);
            } else if (ins->op == IR_EXTERN_CALL) {
                strbuf_push_fmt(out, " ext#%u(%u args)", ins->sym_index, ins->arg_count);
            }
            strbuf_push_char(out, '\n');
        }
    }
}

static bool parse_u64_dec_hex_bin(StrView raw, uint64_t *out_val) {
    uint64_t base = 10u;
    size_t i = 0;
    if (raw.len >= 2u && raw.data[0] == '0') {
        if (raw.data[1] == 'x' || raw.data[1] == 'X') { base = 16u; i = 2u; }
        else if (raw.data[1] == 'b' || raw.data[1] == 'B') { base = 2u; i = 2u; }
    }
    uint64_t acc = 0;
    for (; i < raw.len; i++) {
        char c = raw.data[i];
        if (c == '_') continue;
        uint64_t d = 0;
        if (c >= '0' && c <= '9') d = (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint64_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint64_t)(c - 'A' + 10);
        else return false;
        acc = acc * base + d;
    }
    *out_val = acc;
    return true;
}

static uint64_t parse_float_bits(StrView raw, bool is_neg, const Type *t) {
    char buf[128];
    size_t j = 0;
    for (size_t i = 0; i < raw.len && j < sizeof(buf) - 1u; i++) {
        if (raw.data[i] != '_') buf[j++] = raw.data[i];
    }
    buf[j] = '\0';
    double dv = strtod(buf, NULL);
    if (is_neg) dv = -dv;
    uint64_t bits = 0;
    if (t && t->kind == TY_F32) {
        float fv = (float)dv;
        uint32_t b32 = 0;
        memcpy(&b32, &fv, sizeof(b32));
        bits = (uint64_t)b32;
    } else {
        memcpy(&bits, &dv, sizeof(bits));
    }
    return bits;
}

static int32_t new_slot(IrFunc *fn, Type *type, bool is_param, uint32_t param_index) {
    if (fn->slot_count == fn->slot_cap) {
        uint32_t new_cap = fn->slot_cap ? fn->slot_cap * 2u : 16u;
        IrSlot *grown = (IrSlot *)realloc(fn->slots, new_cap * sizeof(IrSlot));
        if (!grown) return -1;
        fn->slots = grown;
        fn->slot_cap = new_cap;
    }
    IrSlot s;
    s.id = (int32_t)fn->slot_count;
    s.type = type;
    s.is_param = is_param;
    s.param_index = param_index;
    fn->slots[fn->slot_count++] = s;
    return s.id;
}

static uint32_t new_label(IrFunc *fn) { return fn->label_count++; }

static IrInstr *emit(IrFunc *fn, IrOp op) {
    if (fn->instr_count == fn->instr_cap) {
        uint32_t new_cap = fn->instr_cap ? fn->instr_cap * 2u : 32u;
        IrInstr *grown = (IrInstr *)realloc(fn->instrs, new_cap * sizeof(IrInstr));
        if (!grown) return NULL;
        fn->instrs = grown;
        fn->instr_cap = new_cap;
    }
    IrInstr *ins = &fn->instrs[fn->instr_count++];
    memset(ins, 0, sizeof(*ins));
    ins->op = op;
    ins->dst = -1;
    ins->a = -1;
    ins->b = -1;
    ins->line = fn->cur_line;
    return ins;
}

static uint32_t intern_string(IrGenCtx *ctx, StrView data) {
    IrModule *m = ctx->mod;
    for (uint32_t i = 0; i < m->string_count; i++) {
        if (str_eq(m->strings[i].data, data)) return m->strings[i].id;
    }
    if (m->string_count == m->string_cap) {
        uint32_t new_cap = m->string_cap ? m->string_cap * 2u : 8u;
        IrString *grown = (IrString *)realloc(m->strings, new_cap * sizeof(IrString));
        if (!grown) { ctx->failed = true; return 0; }
        m->strings = grown;
        m->string_cap = new_cap;
    }
    uint32_t id = m->string_count++;
    m->strings[id].id = id;
    m->strings[id].data = data;
    return id;
}

static uint32_t register_extern(IrGenCtx *ctx, const Symbol *sym) {
    IrModule *m = ctx->mod;
    for (uint32_t i = 0; i < m->extern_count; i++) {
        if (str_eq(m->externs[i].sym_name, sym->name)) return i;
    }
    if (m->extern_count == m->extern_cap) {
        uint32_t new_cap = m->extern_cap ? m->extern_cap * 2u : 8u;
        IrExtern *grown = (IrExtern *)realloc(m->externs, new_cap * sizeof(IrExtern));
        if (!grown) { ctx->failed = true; return 0; }
        m->externs = grown;
        m->extern_cap = new_cap;
    }
    uint32_t idx = m->extern_count++;
    m->externs[idx].lib_name = sym->lib_name;
    m->externs[idx].sym_name = sym->name;
    m->externs[idx].ret_type = sym->type;
    m->externs[idx].param_types = sym->param_types;
    m->externs[idx].param_count = (uint32_t)sym->param_count;
    return idx;
}

static IrOp map_bin_op(TokenKind op, bool is_float) {
    if (is_float) {
        switch (op) {
            case TOK_PLUS:    return IR_FADD;
            case TOK_MINUS:   return IR_FSUB;
            case TOK_STAR:    return IR_FMUL;
            case TOK_SLASH:   return IR_FDIV;
            case TOK_EQ_EQ:   return IR_FCMP_EQ;
            case TOK_BANG_EQ: return IR_FCMP_NE;
            case TOK_LT:      return IR_FCMP_LT;
            case TOK_LT_EQ:   return IR_FCMP_LE;
            case TOK_GT:      return IR_FCMP_GT;
            case TOK_GT_EQ:   return IR_FCMP_GE;
            default:          return IR_NOP;
        }
    }
    switch (op) {
        case TOK_PLUS:    return IR_ADD;
        case TOK_MINUS:   return IR_SUB;
        case TOK_STAR:    return IR_MUL;
        case TOK_SLASH:   return IR_DIV;
        case TOK_PERCENT: return IR_MOD;
        case TOK_AMP:     return IR_AND;
        case TOK_PIPE:    return IR_OR;
        case TOK_CARET:   return IR_XOR;
        case TOK_SHL:     return IR_SHL;
        case TOK_SHR:     return IR_SHR;
        case TOK_EQ_EQ:   return IR_CMP_EQ;
        case TOK_BANG_EQ: return IR_CMP_NE;
        case TOK_LT:      return IR_CMP_LT;
        case TOK_LT_EQ:   return IR_CMP_LE;
        case TOK_GT:      return IR_CMP_GT;
        case TOK_GT_EQ:   return IR_CMP_GE;
        default:          return IR_NOP;
    }
}

static IrOp map_compound_assign_op(TokenKind op, bool is_float) {
    if (is_float) {
        switch (op) {
            case TOK_PLUS_EQ:  return IR_FADD;
            case TOK_MINUS_EQ: return IR_FSUB;
            case TOK_STAR_EQ:  return IR_FMUL;
            case TOK_SLASH_EQ: return IR_FDIV;
            default:           return IR_NOP;
        }
    }
    switch (op) {
        case TOK_PLUS_EQ:    return IR_ADD;
        case TOK_MINUS_EQ:   return IR_SUB;
        case TOK_STAR_EQ:    return IR_MUL;
        case TOK_SLASH_EQ:   return IR_DIV;
        case TOK_PERCENT_EQ: return IR_MOD;
        case TOK_AMP_EQ:     return IR_AND;
        case TOK_PIPE_EQ:    return IR_OR;
        case TOK_CARET_EQ:   return IR_XOR;
        case TOK_SHL_EQ:     return IR_SHL;
        case TOK_SHR_EQ:     return IR_SHR;
        default:             return IR_NOP;
    }
}

static int32_t lower_expr(IrGenCtx *ctx, const Expr *e);
static void lower_stmt(IrGenCtx *ctx, const Stmt *s);

static void emit_defers_from(IrGenCtx *ctx, uint32_t min_scope, bool pop) {
    /* Snapshot count so defers run in strict LIFO order without mutating mid-iteration. */
    uint32_t saved_count = ctx->defer_count;
    for (int32_t i = (int32_t)saved_count - 1; i >= 0; i--) {
        if (ctx->defers[i].scope_depth < min_scope) break;
        const Stmt *dbody = ctx->defers[i].body;
        /* Temporarily hide already-unwound defers while emitting the defer body. */
        uint32_t prev = ctx->defer_count;
        ctx->defer_count = (uint32_t)i;
        lower_stmt(ctx, dbody);
        ctx->defer_count = prev;
    }
    if (pop) {
        while (ctx->defer_count > 0 && ctx->defers[ctx->defer_count - 1u].scope_depth >= min_scope) {
            ctx->defer_count--;
        }
    }
}

static int32_t emit_enum_construct(
    IrGenCtx *ctx,
    Type *et,
    int32_t vidx,
    const int32_t *payload_slots,
    uint32_t payload_count
) {
    IrFunc *fn = ctx->cur_fn;
    const EnumVariant *ev = &et->variants[vidx];
    int32_t dst = new_slot(fn, et, false, 0);

    IrInstr *z = emit(fn, IR_ZERO_MEM);
    z->dst = dst; z->type = et; z->imm_u64 = (uint64_t)et->size;

    int32_t base = new_slot(fn, ctx->sema->ty_ptr, false, 0);
    IrInstr *ad = emit(fn, IR_ADDR_OF);
    ad->dst = base; ad->a = dst; ad->type = ctx->sema->ty_ptr;

    int32_t tag_slot = new_slot(fn, ctx->sema->ty_u32, false, 0);
    IrInstr *tc = emit(fn, IR_CONST_INT);
    tc->dst = tag_slot; tc->type = ctx->sema->ty_u32; tc->imm_u64 = (uint64_t)ev->tag;

    IrInstr *ts = emit(fn, IR_STORE);
    ts->a = base; ts->b = tag_slot; ts->src_type = ctx->sema->ty_u32;

    for (uint32_t p = 0; p < payload_count; p++) {
        int32_t pptr = new_slot(fn, ctx->sema->ty_ptr, false, 0);
        IrInstr *fp = emit(fn, IR_FIELD_PTR);
        fp->dst = pptr; fp->a = base; fp->imm_u64 = (uint64_t)ev->payload_offsets[p]; fp->type = ctx->sema->ty_ptr;
        IrInstr *ps = emit(fn, IR_STORE);
        ps->a = pptr; ps->b = payload_slots[p]; ps->src_type = ev->payload_types[p];
    }
    return dst;
}

static int32_t lower_const_sym(IrGenCtx *ctx, const Symbol *sym) {
    int32_t dst = new_slot(ctx->cur_fn, sym->type, false, 0);
    if (sym->type->kind == TY_BOOL) {
        IrInstr *ins = emit(ctx->cur_fn, IR_CONST_BOOL);
        ins->dst = dst; ins->type = sym->type; ins->imm_u64 = sym->const_bool ? 1u : 0u;
    } else if (type_is_float(sym->type)) {
        IrInstr *ins = emit(ctx->cur_fn, IR_CONST_FLOAT);
        ins->dst = dst; ins->type = sym->type;
        if (sym->type->kind == TY_F32) {
            float fv = (float)sym->const_f64;
            uint32_t b32 = 0;
            memcpy(&b32, &fv, sizeof(b32));
            ins->imm_u64 = (uint64_t)b32;
        } else {
            memcpy(&ins->imm_u64, &sym->const_f64, sizeof(ins->imm_u64));
        }
    } else if (sym->type->kind == TY_STR) {
        IrInstr *ins = emit(ctx->cur_fn, IR_CONST_STR);
        ins->dst = dst; ins->type = sym->type; ins->str_id = intern_string(ctx, sym->const_str);
    } else if (sym->const_is_null) {
        IrInstr *ins = emit(ctx->cur_fn, IR_CONST_NULL);
        ins->dst = dst; ins->type = sym->type;
    } else {
        uint64_t val = sym->const_is_neg ? ((uint64_t)0 - sym->const_u64) : sym->const_u64;
        IrInstr *ins = emit(ctx->cur_fn, IR_CONST_INT);
        ins->dst = dst; ins->type = sym->type; ins->imm_u64 = val;
    }
    return dst;
}

static bool try_encode_const_prim_array(const Expr *e, Arena *arena, StrView *out_blob);

static int32_t lower_addr_of_lvalue(IrGenCtx *ctx, const Expr *target) {
    if (target->kind == EXPR_IDENT && target->sym_id >= 0) {
        if (ctx->sema->symbols[target->sym_id].kind == SYM_STATE) {
            int32_t dst = new_slot(ctx->cur_fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *ins = emit(ctx->cur_fn, IR_ADDR_GLOBAL);
            ins->dst = dst; ins->sym_index = (uint32_t)ctx->sym_to_global[target->sym_id];
            ins->type = ctx->sema->ty_ptr; ins->src_type = target->resolved_type;
            return dst;
        }
        int32_t var_slot = ctx->sym_to_slot[target->sym_id];
        int32_t dst = new_slot(ctx->cur_fn, ctx->sema->ty_ptr, false, 0);
        IrInstr *ins = emit(ctx->cur_fn, IR_ADDR_OF);
        ins->dst = dst; ins->a = var_slot; ins->type = ctx->sema->ty_ptr; ins->src_type = target->resolved_type;
        return dst;
    }
    if (target->kind == EXPR_UNARY && target->as.unary.op == TOK_STAR) {
        return lower_expr(ctx, target->as.unary.operand);
    }
    if (target->kind == EXPR_FIELD && target->as.field.object &&
        target->as.field.object->resolved_type) {
        const Type *ot = target->as.field.object->resolved_type;
        int32_t base = -1;
        if (ot->kind == TY_STRUCT) {
            base = lower_addr_of_lvalue(ctx, target->as.field.object);
        } else if (ot->kind == TY_TYPED_PTR && ot->elem && ot->elem->kind == TY_STRUCT) {
            base = lower_expr(ctx, target->as.field.object);
        }
        if (base >= 0) {
            int32_t dst = new_slot(ctx->cur_fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *ins = emit(ctx->cur_fn, IR_FIELD_PTR);
            ins->dst = dst; ins->a = base; ins->imm_u64 = (uint64_t)target->as.field.field_offset; ins->type = ctx->sema->ty_ptr;
            return dst;
        }
    }
    if (target->kind == EXPR_INDEX) {
        const Type *obj_t = target->as.index.object->resolved_type;
        int32_t base = -1;
        if (obj_t->kind == TY_ARRAY) {
            if (target->as.index.object->kind == EXPR_IDENT &&
                target->as.index.object->sym_id >= 0 &&
                ctx->sym_ro_str_id[target->as.index.object->sym_id] >= 0) {
                int32_t s_slot = new_slot(ctx->cur_fn, ctx->sema->ty_str, false, 0);
                IrInstr *cs = emit(ctx->cur_fn, IR_CONST_STR);
                cs->dst = s_slot; cs->type = ctx->sema->ty_str;
                cs->str_id = (uint32_t)ctx->sym_ro_str_id[target->as.index.object->sym_id];
                base = new_slot(ctx->cur_fn, ctx->sema->ty_ptr, false, 0);
                IrInstr *gp = emit(ctx->cur_fn, IR_STR_PTR);
                gp->dst = base; gp->a = s_slot; gp->type = ctx->sema->ty_ptr;
            } else if (target->as.index.object->kind == EXPR_ARRAY_LIT) {
                StrView ro_blob = str_view("", 0);
                if (try_encode_const_prim_array(target->as.index.object, ctx->mod->arena, &ro_blob)) {
                    int32_t s_slot = new_slot(ctx->cur_fn, ctx->sema->ty_str, false, 0);
                    IrInstr *cs = emit(ctx->cur_fn, IR_CONST_STR);
                    cs->dst = s_slot; cs->type = ctx->sema->ty_str;
                    cs->str_id = intern_string(ctx, ro_blob);
                    base = new_slot(ctx->cur_fn, ctx->sema->ty_ptr, false, 0);
                    IrInstr *gp = emit(ctx->cur_fn, IR_STR_PTR);
                    gp->dst = base; gp->a = s_slot; gp->type = ctx->sema->ty_ptr;
                } else {
                    int32_t tmp = lower_expr(ctx, target->as.index.object);
                    base = new_slot(ctx->cur_fn, ctx->sema->ty_ptr, false, 0);
                    IrInstr *ad = emit(ctx->cur_fn, IR_ADDR_OF);
                    ad->dst = base; ad->a = tmp; ad->type = ctx->sema->ty_ptr;
                }
            } else {
                base = lower_addr_of_lvalue(ctx, target->as.index.object);
            }
        } else if (obj_t->kind == TY_TYPED_PTR) {
            base = lower_expr(ctx, target->as.index.object);
        } else {
            int32_t sl = lower_expr(ctx, target->as.index.object);
            base = new_slot(ctx->cur_fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *gp = emit(ctx->cur_fn, IR_STR_PTR);
            gp->dst = base; gp->a = sl; gp->type = ctx->sema->ty_ptr;
        }
        int32_t idx = lower_expr(ctx, target->as.index.index);
        if (ctx->safe_mode && obj_t->kind == TY_ARRAY && obj_t->array_len > 0u) {
            Type *it = target->as.index.index->resolved_type;
            int32_t idx_u = new_slot(ctx->cur_fn, ctx->sema->ty_usize, false, 0);
            IrInstr *cv = emit(ctx->cur_fn, IR_CAST);
            cv->dst = idx_u; cv->a = idx; cv->type = ctx->sema->ty_usize; cv->src_type = it ? it : ctx->sema->ty_usize;
            int32_t lim = new_slot(ctx->cur_fn, ctx->sema->ty_usize, false, 0);
            IrInstr *lc = emit(ctx->cur_fn, IR_CONST_INT);
            lc->dst = lim; lc->type = ctx->sema->ty_usize; lc->imm_u64 = (uint64_t)obj_t->array_len;
            int32_t oob = new_slot(ctx->cur_fn, ctx->sema->ty_bool, false, 0);
            IrInstr *cmp = emit(ctx->cur_fn, IR_CMP_GE);
            cmp->dst = oob; cmp->a = idx_u; cmp->b = lim;
            cmp->type = ctx->sema->ty_bool; cmp->src_type = ctx->sema->ty_usize;
            uint32_t lbl_ok = new_label(ctx->cur_fn);
            IrInstr *br = emit(ctx->cur_fn, IR_JMP_UNLESS);
            br->a = oob; br->label_id = lbl_ok;
            (void)emit(ctx->cur_fn, IR_TRAP);
            IrInstr *lok = emit(ctx->cur_fn, IR_LABEL);
            lok->label_id = lbl_ok;
        }
        int32_t dst = new_slot(ctx->cur_fn, ctx->sema->ty_ptr, false, 0);
        IrInstr *ins = emit(ctx->cur_fn, IR_INDEX_PTR);
        ins->dst = dst; ins->a = base; ins->b = idx;
        ins->imm_u64 = (uint64_t)obj_t->elem->size;
        ins->type = ctx->sema->ty_ptr;
        ins->src_type = target->as.index.index->resolved_type;
        return dst;
    }
    diag_error(ctx->diags, 52, target->span, ctx->source_text,
               "internal error: lvalue tidak dapat diambil alamatnya di IR");
    ctx->failed = true;
    return -1;
}

static bool is_const_prim_elem_type(const Type *t) {
    if (!t) return false;
    switch (t->kind) {
        case TY_I8:
        case TY_U8:
        case TY_I16:
        case TY_U16:
        case TY_I32:
        case TY_U32:
        case TY_I64:
        case TY_U64:
        case TY_ISIZE:
        case TY_USIZE:
        case TY_BOOL:
        case TY_F32:
        case TY_F64:
            return t->size == 1u || t->size == 2u || t->size == 4u || t->size == 8u;
        default:
            return false;
    }
}

static bool encode_const_elem(const Expr *elem, const Type *et, uint64_t *out_bits) {
    if (!elem || !et) return false;
    if (et->kind == TY_BOOL) {
        if (elem->kind != EXPR_BOOL) return false;
        *out_bits = elem->as.bool_lit.value ? 1u : 0u;
        return true;
    }
    if (type_is_float(et)) {
        if (elem->kind == EXPR_FLOAT) {
            *out_bits = parse_float_bits(elem->as.float_lit.raw, false, et);
            return true;
        }
        if (elem->kind == EXPR_UNARY && elem->as.unary.op == TOK_MINUS &&
            elem->as.unary.operand && elem->as.unary.operand->kind == EXPR_FLOAT) {
            *out_bits = parse_float_bits(elem->as.unary.operand->as.float_lit.raw, true, et);
            return true;
        }
        return false;
    }
    if (elem->kind == EXPR_CHAR) {
        *out_bits = (uint64_t)elem->as.char_lit.codepoint;
        return true;
    }
    if (elem->kind == EXPR_INT) {
        return parse_u64_dec_hex_bin(elem->as.int_lit.raw, out_bits);
    }
    if (elem->kind == EXPR_UNARY && elem->as.unary.op == TOK_MINUS &&
        elem->as.unary.operand && elem->as.unary.operand->kind == EXPR_INT) {
        uint64_t mag = 0;
        if (!parse_u64_dec_hex_bin(elem->as.unary.operand->as.int_lit.raw, &mag)) return false;
        *out_bits = (uint64_t)0 - mag;
        return true;
    }
    return false;
}

static bool try_encode_const_prim_array(const Expr *e, Arena *arena, StrView *out_blob) {
    if (!e || e->kind != EXPR_ARRAY_LIT || e->as.array_lit.is_repeat) return false;
    if (e->as.array_lit.elem_count < 8u) return false;
    const Type *at = e->resolved_type;
    if (!at || at->kind != TY_ARRAY || !is_const_prim_elem_type(at->elem)) return false;
    size_t n = e->as.array_lit.elem_count;
    size_t esz = (size_t)at->elem->size;
    size_t total = (size_t)at->size;
    if ((size_t)at->array_len != n || total == 0u || total != n * esz) return false;
    for (size_t i = 0; i < n; i++) {
        uint64_t dummy = 0;
        if (!encode_const_elem(e->as.array_lit.elems[i], at->elem, &dummy)) return false;
    }
    uint8_t *buf = (uint8_t *)arena_alloc(arena, total, 1u);
    if (!buf) return false;
    for (size_t i = 0; i < n; i++) {
        uint64_t bits = 0;
        (void)encode_const_elem(e->as.array_lit.elems[i], at->elem, &bits);
        size_t off = i * esz;
        for (size_t k = 0; k < esz; k++) {
            buf[off + k] = (uint8_t)((bits >> (k * 8u)) & 0xFFu);
        }
    }
    *out_blob = str_view((const char *)buf, total);
    return true;
}

static bool stmt_only_indexed_read(const Stmt *s, int32_t sym_id);

static bool expr_only_indexed_read(const Expr *e, int32_t sym_id, bool allow_index_read) {
    if (!e) return true;
    switch (e->kind) {
        case EXPR_IDENT:
            return e->sym_id != sym_id;
        case EXPR_INDEX: {
            if (!expr_only_indexed_read(e->as.index.index, sym_id, true)) return false;
            if (e->as.index.object && e->as.index.object->kind == EXPR_IDENT &&
                e->as.index.object->sym_id == sym_id) {
                return allow_index_read;
            }
            return expr_only_indexed_read(e->as.index.object, sym_id, allow_index_read);
        }
        case EXPR_FIELD:
            if (str_eq_cstr(e->as.field.field, "len") &&
                e->as.field.object && e->as.field.object->kind == EXPR_IDENT &&
                e->as.field.object->sym_id == sym_id) {
                return true;
            }
            return expr_only_indexed_read(e->as.field.object, sym_id, false);
        case EXPR_UNARY:
            if (e->as.unary.op == TOK_AMP) {
                return expr_only_indexed_read(e->as.unary.operand, sym_id, false);
            }
            return expr_only_indexed_read(e->as.unary.operand, sym_id, allow_index_read);
        case EXPR_AWAIT:
        case EXPR_TRY:
            return expr_only_indexed_read(e->as.unary.operand, sym_id, true);
        case EXPR_BINARY:
            return expr_only_indexed_read(e->as.binary.lhs, sym_id, true) &&
                   expr_only_indexed_read(e->as.binary.rhs, sym_id, true);
        case EXPR_CAST:
            return expr_only_indexed_read(e->as.cast.expr, sym_id, true);
        case EXPR_CALL:
            if (!expr_only_indexed_read(e->as.call.callee, sym_id, false)) return false;
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                if (!expr_only_indexed_read(e->as.call.args[i].value, sym_id, true)) return false;
            }
            return true;
        case EXPR_INTERP:
            for (size_t i = 0; i < e->as.interp.part_count; i++) {
                if (e->as.interp.parts[i].is_expr &&
                    !expr_only_indexed_read(e->as.interp.parts[i].expr, sym_id, true)) {
                    return false;
                }
            }
            return true;
        case EXPR_OR_ELSE:
            return expr_only_indexed_read(e->as.or_else.expr, sym_id, true) &&
                   stmt_only_indexed_read(e->as.or_else.fallback, sym_id);
        case EXPR_STRUCT_LIT:
            for (size_t i = 0; i < e->as.struct_lit.item_count; i++) {
                if (!expr_only_indexed_read(e->as.struct_lit.items[i].value, sym_id, true)) return false;
            }
            return true;
        case EXPR_ARRAY_LIT:
            for (size_t i = 0; i < e->as.array_lit.elem_count; i++) {
                if (!expr_only_indexed_read(e->as.array_lit.elems[i], sym_id, true)) return false;
            }
            return true;
        case EXPR_INT:
        case EXPR_FLOAT:
        case EXPR_STRING:
        case EXPR_CHAR:
        case EXPR_BOOL:
        case EXPR_NULL:
        case EXPR_SIZEOF:
            return true;
    }
    return false;
}

static bool stmt_only_indexed_read(const Stmt *s, int32_t sym_id) {
    if (!s) return true;
    switch (s->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < s->as.block.count; i++) {
                if (!stmt_only_indexed_read(s->as.block.stmts[i], sym_id)) return false;
            }
            return true;
        case STMT_LET:
            if (s->as.let_decl.sym_id == sym_id) return true;
            return expr_only_indexed_read(s->as.let_decl.init, sym_id, true);
        case STMT_CONST:
            return expr_only_indexed_read(s->as.const_decl.init, sym_id, true);
        case STMT_RETURN:
            return expr_only_indexed_read(s->as.ret.value, sym_id, true);
        case STMT_DEFER:
            return stmt_only_indexed_read(s->as.defer_stmt.body, sym_id);
        case STMT_IF:
            return expr_only_indexed_read(s->as.if_stmt.cond, sym_id, true) &&
                   stmt_only_indexed_read(s->as.if_stmt.then_blk, sym_id) &&
                   stmt_only_indexed_read(s->as.if_stmt.else_blk, sym_id);
        case STMT_MATCH:
            if (!expr_only_indexed_read(s->as.match_stmt.scrutinee, sym_id, true)) return false;
            for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
                if (!stmt_only_indexed_read(s->as.match_stmt.arms[i].body, sym_id) ||
                    !expr_only_indexed_read(s->as.match_stmt.arms[i].expr, sym_id, true)) {
                    return false;
                }
            }
            return true;
        case STMT_WHILE:
            return expr_only_indexed_read(s->as.while_stmt.cond, sym_id, true) &&
                   stmt_only_indexed_read(s->as.while_stmt.body, sym_id);
        case STMT_FOR:
            if (!expr_only_indexed_read(s->as.for_stmt.start, sym_id, s->as.for_stmt.is_range)) return false;
            if (s->as.for_stmt.is_range && !expr_only_indexed_read(s->as.for_stmt.end, sym_id, true)) return false;
            return stmt_only_indexed_read(s->as.for_stmt.body, sym_id);
        case STMT_ASSIGN:
            return expr_only_indexed_read(s->as.assign.target, sym_id, false) &&
                   expr_only_indexed_read(s->as.assign.value, sym_id, true);
        case STMT_EXPR:
            return expr_only_indexed_read(s->as.expr_stmt.expr, sym_id, true);
        case STMT_ASM:
        case STMT_BREAK:
        case STMT_CONTINUE:
            return true;
    }
    return false;
}

static void emit_ro_array_copy(IrGenCtx *ctx, int32_t dst_slot, const Type *at, uint32_t str_id) {
    IrFunc *fn = ctx->cur_fn;
    int32_t s_slot = new_slot(fn, ctx->sema->ty_str, false, 0);
    IrInstr *cs = emit(fn, IR_CONST_STR);
    cs->dst = s_slot; cs->type = ctx->sema->ty_str; cs->str_id = str_id;
    int32_t src_base = new_slot(fn, ctx->sema->ty_ptr, false, 0);
    IrInstr *gp = emit(fn, IR_STR_PTR);
    gp->dst = src_base; gp->a = s_slot; gp->type = ctx->sema->ty_ptr;
    int32_t dst_base = new_slot(fn, ctx->sema->ty_ptr, false, 0);
    IrInstr *ad = emit(fn, IR_ADDR_OF);
    ad->dst = dst_base; ad->a = dst_slot; ad->type = ctx->sema->ty_ptr;

    uint32_t lbl_cond = new_label(fn);
    uint32_t lbl_end  = new_label(fn);
    int32_t idx = new_slot(fn, ctx->sema->ty_usize, false, 0);
    int32_t lim = new_slot(fn, ctx->sema->ty_usize, false, 0);
    int32_t one = new_slot(fn, ctx->sema->ty_usize, false, 0);
    IrInstr *ci = emit(fn, IR_CONST_INT);
    ci->dst = idx; ci->type = ctx->sema->ty_usize; ci->imm_u64 = 0u;
    IrInstr *cl = emit(fn, IR_CONST_INT);
    cl->dst = lim; cl->type = ctx->sema->ty_usize; cl->imm_u64 = (uint64_t)at->array_len;
    IrInstr *co = emit(fn, IR_CONST_INT);
    co->dst = one; co->type = ctx->sema->ty_usize; co->imm_u64 = 1u;

    IrInstr *lc = emit(fn, IR_LABEL); lc->label_id = lbl_cond;
    int32_t cond = new_slot(fn, ctx->sema->ty_bool, false, 0);
    IrInstr *cmp = emit(fn, IR_CMP_LT);
    cmp->dst = cond; cmp->a = idx; cmp->b = lim;
    cmp->type = ctx->sema->ty_bool; cmp->src_type = ctx->sema->ty_usize;
    IrInstr *br = emit(fn, IR_JMP_UNLESS); br->a = cond; br->label_id = lbl_end;

    int32_t sp = new_slot(fn, ctx->sema->ty_ptr, false, 0);
    IrInstr *sip = emit(fn, IR_INDEX_PTR);
    sip->dst = sp; sip->a = src_base; sip->b = idx;
    sip->imm_u64 = (uint64_t)at->elem->size; sip->type = ctx->sema->ty_ptr; sip->src_type = ctx->sema->ty_usize;
    int32_t dp = new_slot(fn, ctx->sema->ty_ptr, false, 0);
    IrInstr *dip = emit(fn, IR_INDEX_PTR);
    dip->dst = dp; dip->a = dst_base; dip->b = idx;
    dip->imm_u64 = (uint64_t)at->elem->size; dip->type = ctx->sema->ty_ptr; dip->src_type = ctx->sema->ty_usize;
    int32_t val = new_slot(fn, at->elem, false, 0);
    IrInstr *ld = emit(fn, IR_LOAD);
    ld->dst = val; ld->a = sp; ld->type = at->elem; ld->src_type = at->elem;
    IrInstr *st = emit(fn, IR_STORE);
    st->a = dp; st->b = val; st->src_type = at->elem;

    IrInstr *inc = emit(fn, IR_ADD);
    inc->dst = idx; inc->a = idx; inc->b = one;
    inc->type = ctx->sema->ty_usize; inc->src_type = ctx->sema->ty_usize;
    IrInstr *jb = emit(fn, IR_JMP); jb->label_id = lbl_cond;
    IrInstr *le = emit(fn, IR_LABEL); le->label_id = lbl_end;
}

static int32_t lower_expr(IrGenCtx *ctx, const Expr *e) {
    if (!e || ctx->failed) return -1;
    IrFunc *fn = ctx->cur_fn;

    switch (e->kind) {
        case EXPR_INT: {
            uint64_t val = 0;
            parse_u64_dec_hex_bin(e->as.int_lit.raw, &val);
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            IrInstr *ins = emit(fn, IR_CONST_INT);
            ins->dst = dst; ins->type = e->resolved_type; ins->imm_u64 = val;
            return dst;
        }
        case EXPR_FLOAT: {
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            IrInstr *ins = emit(fn, IR_CONST_FLOAT);
            ins->dst = dst; ins->type = e->resolved_type;
            ins->imm_u64 = parse_float_bits(e->as.float_lit.raw, false, e->resolved_type);
            return dst;
        }
        case EXPR_CHAR: {
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            IrInstr *ins = emit(fn, IR_CONST_INT);
            ins->dst = dst; ins->type = e->resolved_type; ins->imm_u64 = (uint64_t)e->as.char_lit.codepoint;
            return dst;
        }
        case EXPR_BOOL: {
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            IrInstr *ins = emit(fn, IR_CONST_BOOL);
            ins->dst = dst; ins->type = e->resolved_type; ins->imm_u64 = e->as.bool_lit.value ? 1u : 0u;
            return dst;
        }
        case EXPR_NULL: {
            int32_t dst = new_slot(fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *ins = emit(fn, IR_CONST_NULL);
            ins->dst = dst; ins->type = ctx->sema->ty_ptr;
            return dst;
        }
        case EXPR_STRING: {
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            IrInstr *ins = emit(fn, IR_CONST_STR);
            ins->dst = dst; ins->type = e->resolved_type; ins->str_id = intern_string(ctx, e->as.str_lit.value);
            return dst;
        }
        case EXPR_INTERP: {
            ctx->mod->needs_fmt_rt = true;
            size_t pc = e->as.interp.part_count;
            int32_t *slots = (int32_t *)calloc(pc ? pc : 1u, sizeof(int32_t));
            if (!slots) { ctx->failed = true; return -1; }
            /* Evaluate all sub-expressions first to keep the shared format buffer re-entrancy safe. */
            for (size_t i = 0; i < pc; i++) {
                const InterpPart *pt = &e->as.interp.parts[i];
                if (pt->is_expr) {
                    slots[i] = lower_expr(ctx, pt->expr);
                } else {
                    int32_t s = new_slot(fn, ctx->sema->ty_str, false, 0);
                    IrInstr *cs = emit(fn, IR_CONST_STR);
                    cs->dst = s; cs->type = ctx->sema->ty_str; cs->str_id = intern_string(ctx, pt->text);
                    slots[i] = s;
                }
            }
            int32_t dst = new_slot(fn, ctx->sema->ty_str, false, 0);
            IrInstr *beg = emit(fn, IR_FMT_BEGIN);
            beg->dst = dst; beg->type = ctx->sema->ty_str;
            for (size_t i = 0; i < pc; i++) {
                const InterpPart *pt = &e->as.interp.parts[i];
                Type *ty = pt->is_expr ? pt->expr->resolved_type : ctx->sema->ty_str;
                IrInstr *ap = emit(fn, (ty->kind == TY_STR) ? IR_FMT_APPEND_STR : IR_FMT_APPEND_INT);
                ap->dst = dst; ap->a = slots[i]; ap->type = ctx->sema->ty_str; ap->src_type = ty;
            }
            IrInstr *fin = emit(fn, IR_FMT_FINISH);
            fin->dst = dst; fin->type = ctx->sema->ty_str;
            free(slots);
            return dst;
        }
        case EXPR_AWAIT:
            return lower_expr(ctx, e->as.unary.operand);
        case EXPR_TRY: {
            Type *et = e->as.unary.operand->resolved_type;
            int32_t eval = lower_expr(ctx, e->as.unary.operand);
            int32_t ebase = new_slot(fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *ad = emit(fn, IR_ADDR_OF);
            ad->dst = ebase; ad->a = eval; ad->type = ctx->sema->ty_ptr;

            int32_t tag_slot = new_slot(fn, ctx->sema->ty_u32, false, 0);
            IrInstr *ldt = emit(fn, IR_LOAD);
            ldt->dst = tag_slot; ldt->a = ebase; ldt->type = ctx->sema->ty_u32; ldt->src_type = ctx->sema->ty_u32;

            bool is_opt = (et->enum_builtin == 1u);
            int32_t ok_tag = new_slot(fn, ctx->sema->ty_u32, false, 0);
            IrInstr *ct = emit(fn, IR_CONST_INT);
            ct->dst = ok_tag; ct->type = ctx->sema->ty_u32; ct->imm_u64 = is_opt ? 1u : 0u;

            int32_t is_ok = new_slot(fn, ctx->sema->ty_bool, false, 0);
            IrInstr *cmp = emit(fn, IR_CMP_EQ);
            cmp->dst = is_ok; cmp->a = tag_slot; cmp->b = ok_tag;
            cmp->type = ctx->sema->ty_bool; cmp->src_type = ctx->sema->ty_u32;

            uint32_t lbl_ok = new_label(fn);
            IrInstr *br = emit(fn, IR_JMP_IF);
            br->a = is_ok; br->label_id = lbl_ok;

            /* Early return None or Err(payload) after running active defers in LIFO order. */
            int32_t ret_enum = -1;
            if (is_opt) {
                ret_enum = emit_enum_construct(ctx, fn->ret_type, 0, NULL, 0);
            } else {
                const EnumVariant *ev_in = &et->variants[1];
                int32_t eptr = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                IrInstr *efp = emit(fn, IR_FIELD_PTR);
                efp->dst = eptr; efp->a = ebase; efp->imm_u64 = (uint64_t)ev_in->payload_offsets[0]; efp->type = ctx->sema->ty_ptr;
                int32_t err_val = new_slot(fn, ev_in->payload_types[0], false, 0);
                IrInstr *eld = emit(fn, IR_LOAD);
                eld->dst = err_val; eld->a = eptr; eld->type = ev_in->payload_types[0]; eld->src_type = ev_in->payload_types[0];
                ret_enum = emit_enum_construct(ctx, fn->ret_type, 1, &err_val, 1);
            }
            emit_defers_from(ctx, 1u, false);
            IrInstr *rt = emit(fn, IR_RET);
            rt->a = ret_enum; rt->type = fn->ret_type;

            IrInstr *lok = emit(fn, IR_LABEL);
            lok->label_id = lbl_ok;
            const EnumVariant *ok_ev = &et->variants[is_opt ? 1 : 0];
            int32_t optr = new_slot(fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *ofp = emit(fn, IR_FIELD_PTR);
            ofp->dst = optr; ofp->a = ebase; ofp->imm_u64 = (uint64_t)ok_ev->payload_offsets[0]; ofp->type = ctx->sema->ty_ptr;
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            IrInstr *old = emit(fn, IR_LOAD);
            old->dst = dst; old->a = optr; old->type = e->resolved_type; old->src_type = e->resolved_type;
            return dst;
        }
        case EXPR_OR_ELSE: {
            Type *et = e->as.or_else.expr->resolved_type;
            int32_t eval = lower_expr(ctx, e->as.or_else.expr);
            int32_t ebase = new_slot(fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *ad = emit(fn, IR_ADDR_OF);
            ad->dst = ebase; ad->a = eval; ad->type = ctx->sema->ty_ptr;

            int32_t tag_slot = new_slot(fn, ctx->sema->ty_u32, false, 0);
            IrInstr *ldt = emit(fn, IR_LOAD);
            ldt->dst = tag_slot; ldt->a = ebase; ldt->type = ctx->sema->ty_u32; ldt->src_type = ctx->sema->ty_u32;

            bool is_opt = (et->enum_builtin == 1u);
            int32_t ok_tag = new_slot(fn, ctx->sema->ty_u32, false, 0);
            IrInstr *ct = emit(fn, IR_CONST_INT);
            ct->dst = ok_tag; ct->type = ctx->sema->ty_u32; ct->imm_u64 = is_opt ? 1u : 0u;

            int32_t is_ok = new_slot(fn, ctx->sema->ty_bool, false, 0);
            IrInstr *cmp = emit(fn, IR_CMP_EQ);
            cmp->dst = is_ok; cmp->a = tag_slot; cmp->b = ok_tag;
            cmp->type = ctx->sema->ty_bool; cmp->src_type = ctx->sema->ty_u32;

            uint32_t lbl_ok = new_label(fn);
            uint32_t lbl_end = new_label(fn);
            IrInstr *br = emit(fn, IR_JMP_IF);
            br->a = is_ok; br->label_id = lbl_ok;

            bool has_val = (e->resolved_type && e->resolved_type->kind != TY_VOID);
            int32_t dst = has_val ? new_slot(fn, e->resolved_type, false, 0) : -1;

            const Stmt *blk = e->as.or_else.fallback;
            if (blk && blk->kind == STMT_BLOCK) {
                for (size_t i = 0; i < blk->as.block.count; i++) {
                    const Stmt *st = blk->as.block.stmts[i];
                    if (i + 1u == blk->as.block.count && st->kind == STMT_EXPR && has_val) {
                        int32_t fb = lower_expr(ctx, st->as.expr_stmt.expr);
                        IrInstr *cp = emit(fn, IR_COPY);
                        cp->dst = dst; cp->a = fb; cp->type = e->resolved_type;
                    } else {
                        lower_stmt(ctx, st);
                    }
                }
            }
            IrInstr *je = emit(fn, IR_JMP);
            je->label_id = lbl_end;

            IrInstr *lok = emit(fn, IR_LABEL);
            lok->label_id = lbl_ok;
            if (has_val) {
                const EnumVariant *ok_ev = &et->variants[is_opt ? 1 : 0];
                int32_t optr = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                IrInstr *ofp = emit(fn, IR_FIELD_PTR);
                ofp->dst = optr; ofp->a = ebase; ofp->imm_u64 = (uint64_t)ok_ev->payload_offsets[0]; ofp->type = ctx->sema->ty_ptr;
                IrInstr *old = emit(fn, IR_LOAD);
                old->dst = dst; old->a = optr; old->type = e->resolved_type; old->src_type = e->resolved_type;
            }
            IrInstr *lend = emit(fn, IR_LABEL);
            lend->label_id = lbl_end;
            return dst;
        }
        case EXPR_SIZEOF: {
            int32_t dst = new_slot(fn, ctx->sema->ty_usize, false, 0);
            IrInstr *ins = emit(fn, IR_CONST_INT);
            ins->dst = dst; ins->type = ctx->sema->ty_usize;
            ins->imm_u64 = e->as.sizeof_expr.resolved_target ? (uint64_t)e->as.sizeof_expr.resolved_target->size : 0u;
            return dst;
        }
        case EXPR_STRUCT_LIT: {
            Type *st = e->resolved_type;
            int32_t dst = new_slot(fn, st, false, 0);
            IrInstr *z = emit(fn, IR_ZERO_MEM);
            z->dst = dst; z->type = st; z->imm_u64 = (uint64_t)st->size;

            for (size_t i = 0; i < e->as.struct_lit.item_count; i++) {
                const StructInitItem *it = &e->as.struct_lit.items[i];
                Type *ft = NULL;
                uint32_t foff = 0;
                if (st->kind == TY_STR) {
                    if (str_eq_cstr(it->name, "ptr")) { ft = ctx->sema->ty_ptr; foff = 0u; }
                    else if (str_eq_cstr(it->name, "len")) { ft = ctx->sema->ty_usize; foff = ctx->sema->ty_ptr->size; }
                } else {
                    for (uint32_t f = 0; f < st->field_count; f++) {
                        if (str_eq(st->fields[f].name, it->name)) { ft = st->fields[f].type; foff = st->fields[f].offset; break; }
                    }
                }
                if (!ft) continue;
                int32_t base = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                IrInstr *ad = emit(fn, IR_ADDR_OF);
                ad->dst = base; ad->a = dst; ad->type = ctx->sema->ty_ptr;

                int32_t fptr = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                IrInstr *fp = emit(fn, IR_FIELD_PTR);
                fp->dst = fptr; fp->a = base; fp->imm_u64 = (uint64_t)foff; fp->type = ctx->sema->ty_ptr;

                int32_t val = lower_expr(ctx, it->value);
                IrInstr *store = emit(fn, IR_STORE);
                store->a = fptr; store->b = val; store->src_type = ft;
            }
            return dst;
        }
        case EXPR_IDENT: {
            if (e->variant_index >= 0 && e->resolved_type->kind == TY_ENUM) {
                return emit_enum_construct(ctx, e->resolved_type, e->variant_index, NULL, 0);
            }
            const Symbol *sym = &ctx->sema->symbols[e->sym_id];
            if (sym->kind == SYM_CONST) return lower_const_sym(ctx, sym);
            if (sym->kind == SYM_STATE) {
                int32_t dst = new_slot(fn, sym->type, false, 0);
                IrInstr *lg = emit(fn, IR_LOAD_GLOBAL);
                lg->dst = dst; lg->sym_index = (uint32_t)ctx->sym_to_global[sym->id];
                lg->type = sym->type;
                return dst;
            }
            return ctx->sym_to_slot[e->sym_id];
        }
        case EXPR_UNARY: {
            TokenKind op = e->as.unary.op;
            if (op == TOK_MINUS && e->as.unary.operand->kind == EXPR_INT) {
                uint64_t mag = 0;
                parse_u64_dec_hex_bin(e->as.unary.operand->as.int_lit.raw, &mag);
                int32_t dst = new_slot(fn, e->resolved_type, false, 0);
                IrInstr *ins = emit(fn, IR_CONST_INT);
                ins->dst = dst; ins->type = e->resolved_type; ins->imm_u64 = (uint64_t)0 - mag;
                return dst;
            }
            if (op == TOK_MINUS && e->as.unary.operand->kind == EXPR_FLOAT) {
                int32_t dst = new_slot(fn, e->resolved_type, false, 0);
                IrInstr *ins = emit(fn, IR_CONST_FLOAT);
                ins->dst = dst; ins->type = e->resolved_type;
                ins->imm_u64 = parse_float_bits(e->as.unary.operand->as.float_lit.raw, true, e->resolved_type);
                return dst;
            }
            if (op == TOK_AMP) return lower_addr_of_lvalue(ctx, e->as.unary.operand);
            int32_t src = lower_expr(ctx, e->as.unary.operand);
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            if (op == TOK_STAR) {
                IrInstr *ins = emit(fn, IR_LOAD);
                ins->dst = dst; ins->a = src; ins->type = e->resolved_type;
                ins->src_type = e->resolved_type;
            } else if (op == TOK_MINUS) {
                IrInstr *ins = emit(fn, type_is_float(e->resolved_type) ? IR_FNEG : IR_NEG);
                ins->dst = dst; ins->a = src; ins->type = e->resolved_type; ins->src_type = e->resolved_type;
            } else {
                IrInstr *ins = emit(fn, IR_NOT);
                ins->dst = dst; ins->a = src; ins->type = e->resolved_type; ins->src_type = e->resolved_type;
            }
            return dst;
        }
        case EXPR_BINARY: {
            TokenKind op = e->as.binary.op;
            if (op == TOK_AMP_AMP || op == TOK_PIPE_PIPE) {
                int32_t res = new_slot(fn, ctx->sema->ty_bool, false, 0);
                uint32_t lbl_end = new_label(fn);
                int32_t lhs = lower_expr(ctx, e->as.binary.lhs);

                IrInstr *init = emit(fn, IR_CONST_BOOL);
                init->dst = res; init->type = ctx->sema->ty_bool;
                init->imm_u64 = (op == TOK_PIPE_PIPE) ? 1u : 0u;

                IrInstr *br = emit(fn, (op == TOK_AMP_AMP) ? IR_JMP_UNLESS : IR_JMP_IF);
                br->a = lhs; br->label_id = lbl_end;

                int32_t rhs = lower_expr(ctx, e->as.binary.rhs);
                IrInstr *cp = emit(fn, IR_COPY);
                cp->dst = res; cp->a = rhs; cp->type = ctx->sema->ty_bool;

                IrInstr *end = emit(fn, IR_LABEL);
                end->label_id = lbl_end;
                return res;
            }
            int32_t lhs = lower_expr(ctx, e->as.binary.lhs);
            int32_t rhs = lower_expr(ctx, e->as.binary.rhs);
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            Type *op_ty = e->as.binary.lhs->resolved_type;
            if (op_ty && op_ty->kind == TY_NULL) op_ty = e->as.binary.rhs->resolved_type;
            IrInstr *ins = emit(fn, map_bin_op(op, type_is_float(op_ty)));
            ins->dst = dst; ins->a = lhs; ins->b = rhs;
            ins->type = e->resolved_type; ins->src_type = op_ty;
            return dst;
        }
        case EXPR_CAST: {
            int32_t src = lower_expr(ctx, e->as.cast.expr);
            Type *st = e->as.cast.expr->resolved_type;
            Type *dt = e->resolved_type;
            int32_t dst = new_slot(fn, dt, false, 0);
            IrOp op = IR_CAST;
            if (type_is_int(st) && type_is_float(dt))        op = IR_ITOF;
            else if (type_is_float(st) && type_is_int(dt))   op = IR_FTOI;
            else if (type_is_float(st) && type_is_float(dt)) op = IR_FCAST;
            IrInstr *ins = emit(fn, op);
            ins->dst = dst; ins->a = src; ins->type = dt; ins->src_type = st;
            return dst;
        }
        case EXPR_FIELD: {
            if (e->as.field.is_enum_unit && e->variant_index >= 0) {
                return emit_enum_construct(ctx, e->resolved_type, e->variant_index, NULL, 0);
            }
            if (e->as.field.is_ui_value) {
                int32_t dst = new_slot(fn, ctx->sema->ty_i64, false, 0);
                IrInstr *gv = emit(fn, IR_UI_GET_VALUE);
                gv->dst = dst;
                gv->type = ctx->sema->ty_i64;
                gv->imm_u64 = (uint64_t)e->as.field.ui_widget_id;
                return dst;
            }
            if (e->as.field.is_ui_text) {
                int32_t dst = new_slot(fn, ctx->sema->ty_str, false, 0);
                IrInstr *gt = emit(fn, IR_UI_GET_TEXT);
                gt->dst = dst;
                gt->type = ctx->sema->ty_str;
                gt->imm_u64 = (uint64_t)e->as.field.ui_widget_id;
                return dst;
            }
            const Type *obj_t = e->as.field.object->resolved_type;
            if (obj_t->kind == TY_STR || obj_t->kind == TY_SLICE) {
                int32_t obj = lower_expr(ctx, e->as.field.object);
                int32_t dst = new_slot(fn, e->resolved_type, false, 0);
                IrOp op = str_eq_cstr(e->as.field.field, "ptr") ? IR_STR_PTR : IR_STR_LEN;
                IrInstr *ins = emit(fn, op);
                ins->dst = dst; ins->a = obj; ins->type = e->resolved_type;
                return dst;
            }
            if (obj_t->kind == TY_ARRAY) {
                if (str_eq_cstr(e->as.field.field, "ptr")) {
                    return lower_addr_of_lvalue(ctx, e->as.field.object);
                }
                int32_t dst = new_slot(fn, ctx->sema->ty_usize, false, 0);
                IrInstr *ins = emit(fn, IR_CONST_INT);
                ins->dst = dst; ins->type = ctx->sema->ty_usize; ins->imm_u64 = (uint64_t)obj_t->array_len;
                return dst;
            }
            int32_t addr = lower_addr_of_lvalue(ctx, e);
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            IrInstr *ld = emit(fn, IR_LOAD);
            ld->dst = dst; ld->a = addr; ld->type = e->resolved_type; ld->src_type = e->resolved_type;
            return dst;
        }
        case EXPR_ARRAY_LIT: {
            Type *at = e->resolved_type;
            StrView ro_blob = str_view("", 0);
            if (try_encode_const_prim_array(e, ctx->mod->arena, &ro_blob)) {
                int32_t dst = new_slot(fn, at, false, 0);
                uint32_t sid = intern_string(ctx, ro_blob);
                emit_ro_array_copy(ctx, dst, at, sid);
                return dst;
            }
            int32_t dst = new_slot(fn, at, false, 0);
            IrInstr *z = emit(fn, IR_ZERO_MEM);
            z->dst = dst; z->type = at; z->imm_u64 = (uint64_t)at->size;
            if (e->as.array_lit.is_repeat && e->as.array_lit.elem_count == 1u) {
                const Expr *elem0 = e->as.array_lit.elems[0];
                bool is_zero = false;
                if (elem0->kind == EXPR_BOOL && !elem0->as.bool_lit.value) {
                    is_zero = true;
                } else if (elem0->kind == EXPR_INT) {
                    StrView r = elem0->as.int_lit.raw;
                    size_t p = 0;
                    if (r.len >= 2u && r.data[0] == '0' &&
                        (r.data[1] == 'x' || r.data[1] == 'X' || r.data[1] == 'b' || r.data[1] == 'B' ||
                         r.data[1] == 'o' || r.data[1] == 'O')) {
                        p = 2u;
                    }
                    bool any_digit = false, all_zero = true;
                    for (; p < r.len; p++) {
                        char ch = r.data[p];
                        if (ch == '_') continue;
                        if (ch == 'i' || ch == 'I' || ch == 'u' || ch == 'U') break;
                        any_digit = true;
                        if (ch != '0') { all_zero = false; break; }
                    }
                    is_zero = any_digit && all_zero;
                } else if (elem0->kind == EXPR_FLOAT) {
                    StrView r = elem0->as.float_lit.raw;
                    char fbuf[64];
                    size_t fn_len = 0;
                    for (size_t p = 0; p < r.len && fn_len + 1u < sizeof(fbuf); p++) {
                        char ch = r.data[p];
                        if (ch == '_') continue;
                        if (ch == 'f' || ch == 'F') break;
                        fbuf[fn_len++] = ch;
                    }
                    fbuf[fn_len] = '\0';
                    if (fn_len > 0 && fbuf[0] != '-') {
                        char *endp = NULL;
                        double dv = strtod(fbuf, &endp);
                        if (endp == fbuf + fn_len && dv == 0.0) is_zero = true;
                    }
                }
                if (is_zero) return dst; /* Already zero-initialized! */
            }
            int32_t base = new_slot(fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *ad = emit(fn, IR_ADDR_OF);
            ad->dst = base; ad->a = dst; ad->type = ctx->sema->ty_ptr;
            uint64_t esz = (uint64_t)at->elem->size;
            if (e->as.array_lit.is_repeat) {
                int32_t val = lower_expr(ctx, e->as.array_lit.elems[0]);
                if (e->as.array_lit.repeat_count > 16u) {
                    uint32_t lbl_cond = new_label(fn);
                    uint32_t lbl_end  = new_label(fn);
                    int32_t idx = new_slot(fn, ctx->sema->ty_usize, false, 0);
                    int32_t lim = new_slot(fn, ctx->sema->ty_usize, false, 0);
                    int32_t one = new_slot(fn, ctx->sema->ty_usize, false, 0);
                    IrInstr *ci = emit(fn, IR_CONST_INT);
                    ci->dst = idx; ci->type = ctx->sema->ty_usize; ci->imm_u64 = 0u;
                    IrInstr *cl = emit(fn, IR_CONST_INT);
                    cl->dst = lim; cl->type = ctx->sema->ty_usize; cl->imm_u64 = (uint64_t)e->as.array_lit.repeat_count;
                    IrInstr *co = emit(fn, IR_CONST_INT);
                    co->dst = one; co->type = ctx->sema->ty_usize; co->imm_u64 = 1u;
                    IrInstr *lc = emit(fn, IR_LABEL); lc->label_id = lbl_cond;
                    int32_t cond = new_slot(fn, ctx->sema->ty_bool, false, 0);
                    IrInstr *cmp = emit(fn, IR_CMP_LT);
                    cmp->dst = cond; cmp->a = idx; cmp->b = lim;
                    cmp->type = ctx->sema->ty_bool; cmp->src_type = ctx->sema->ty_usize;
                    IrInstr *br = emit(fn, IR_JMP_UNLESS); br->a = cond; br->label_id = lbl_end;
                    int32_t ep = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                    IrInstr *ip = emit(fn, IR_INDEX_PTR);
                    ip->dst = ep; ip->a = base; ip->b = idx;
                    ip->imm_u64 = esz; ip->type = ctx->sema->ty_ptr; ip->src_type = ctx->sema->ty_usize;
                    IrInstr *st = emit(fn, IR_STORE);
                    st->a = ep; st->b = val; st->src_type = at->elem;
                    IrInstr *inc = emit(fn, IR_ADD);
                    inc->dst = idx; inc->a = idx; inc->b = one;
                    inc->type = ctx->sema->ty_usize; inc->src_type = ctx->sema->ty_usize;
                    IrInstr *jb = emit(fn, IR_JMP); jb->label_id = lbl_cond;
                    IrInstr *le = emit(fn, IR_LABEL); le->label_id = lbl_end;
                } else {
                    for (uint32_t i = 0; i < e->as.array_lit.repeat_count; i++) {
                        int32_t ep = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                        IrInstr *fp = emit(fn, IR_FIELD_PTR);
                        fp->dst = ep; fp->a = base; fp->imm_u64 = (uint64_t)i * esz; fp->type = ctx->sema->ty_ptr;
                        IrInstr *st = emit(fn, IR_STORE);
                        st->a = ep; st->b = val; st->src_type = at->elem;
                    }
                }
            } else {
                for (size_t i = 0; i < e->as.array_lit.elem_count; i++) {
                    int32_t val = lower_expr(ctx, e->as.array_lit.elems[i]);
                    int32_t ep = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                    IrInstr *fp = emit(fn, IR_FIELD_PTR);
                    fp->dst = ep; fp->a = base; fp->imm_u64 = (uint64_t)i * esz; fp->type = ctx->sema->ty_ptr;
                    IrInstr *st = emit(fn, IR_STORE);
                    st->a = ep; st->b = val; st->src_type = at->elem;
                }
            }
            return dst;
        }
        case EXPR_INDEX: {
            int32_t addr = lower_addr_of_lvalue(ctx, e);
            int32_t dst = new_slot(fn, e->resolved_type, false, 0);
            IrInstr *ld = emit(fn, IR_LOAD);
            ld->dst = dst; ld->a = addr; ld->type = e->resolved_type; ld->src_type = e->resolved_type;
            return dst;
        }
        case EXPR_CALL: {
            if (e->sym_id < 0 && e->as.call.callee && e->as.call.callee->kind == EXPR_IDENT &&
                str_eq_cstr(e->as.call.callee->as.ident.name, "fn_addr")) {
                int32_t fsym = e->as.call.args[0].value->sym_id;
                int32_t dst = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                IrInstr *ins = emit(fn, IR_ADDR_FN);
                ins->dst = dst; ins->type = ctx->sema->ty_ptr;
                ins->sym_index = ctx->sym_to_fn[fsym];
                return dst;
            }
            if (e->sym_id < 0 && e->as.call.callee && e->as.call.callee->kind == EXPR_IDENT &&
                str_eq_cstr(e->as.call.callee->as.ident.name, "call_ptr")) {
                uint32_t argc = (uint32_t)e->as.call.arg_count;
                int32_t fn_slot = lower_expr(ctx, e->as.call.args[0].value);
                uint32_t call_argc = argc - 1u;
                int32_t *arg_slots = NULL;
                if (call_argc > 0) {
                    arg_slots = (int32_t *)arena_alloc(ctx->mod->arena, call_argc * sizeof(int32_t), 4u);
                    for (uint32_t i = 0; i < call_argc; i++) {
                        arg_slots[i] = lower_expr(ctx, e->as.call.args[i + 1u].value);
                    }
                }
                int32_t dst = new_slot(fn, ctx->sema->ty_i64, false, 0);
                IrInstr *ins = emit(fn, IR_CALL_IND);
                ins->dst = dst;
                ins->a = fn_slot;
                ins->type = ctx->sema->ty_i64;
                ins->args = arg_slots;
                ins->arg_count = call_argc;
                return dst;
            }
            uint32_t argc = (uint32_t)e->as.call.arg_count;
            int32_t *arg_slots = NULL;
            if (argc > 0) {
                arg_slots = (int32_t *)arena_alloc(ctx->mod->arena, argc * sizeof(int32_t), 4u);
                for (uint32_t i = 0; i < argc; i++) {
                    arg_slots[i] = lower_expr(ctx, e->as.call.args[i].value);
                }
            }
            if (e->as.call.is_enum_ctor) {
                return emit_enum_construct(ctx, e->resolved_type, e->variant_index, arg_slots, argc);
            }
            if (e->sym_id < 0 && e->as.call.callee && e->as.call.callee->kind == EXPR_IDENT) {
                StrView bn = e->as.call.callee->as.ident.name;
                if (str_eq_cstr(bn, "atomic_fence")) {
                    (void)emit(fn, IR_FENCE);
                    return -1;
                }
                if (str_eq_cstr(bn, "hw_dot_f32") || str_eq_cstr(bn, "hw_dot_f64")) {
                    bool is_f32 = str_eq_cstr(bn, "hw_dot_f32");
                    Type *rt = is_f32 ? ctx->sema->ty_f32 : ctx->sema->ty_f64;
                    int32_t dst = new_slot(fn, rt, false, 0);
                    IrInstr *ins = emit(fn, is_f32 ? IR_SIMD_DOT_F32 : IR_SIMD_DOT_F64);
                    ins->dst = dst; ins->a = arg_slots[0]; ins->b = arg_slots[1];
                    ins->args = &arg_slots[2]; ins->arg_count = 1u;
                    ins->type = rt; ins->src_type = rt;
                    return dst;
                }
                if (str_eq_cstr(bn, "hw_blend_premul")) {
                    IrInstr *ins = emit(fn, IR_SIMD_BLEND_PREMUL);
                    ins->a = arg_slots[0]; ins->b = arg_slots[1];
                    ins->args = &arg_slots[2]; ins->arg_count = 1u;
                    ins->type = ctx->sema->ty_void; ins->src_type = ctx->sema->ty_u32;
                    return -1;
                }
                bool is_i32 = str_eq_cstr(bn, "atomic_load_i32") || str_eq_cstr(bn, "atomic_store_i32") ||
                              str_eq_cstr(bn, "atomic_cas_i32") || str_eq_cstr(bn, "atomic_faa_i32");
                Type *vt = is_i32 ? ctx->sema->ty_i32 : ctx->sema->ty_i64;
                if (str_eq_cstr(bn, "atomic_load_i32") || str_eq_cstr(bn, "atomic_load_i64")) {
                    int32_t dst = new_slot(fn, vt, false, 0);
                    IrInstr *ins = emit(fn, IR_ATOMIC_LOAD);
                    ins->dst = dst; ins->a = arg_slots[0]; ins->type = vt; ins->src_type = vt;
                    return dst;
                }
                if (str_eq_cstr(bn, "atomic_store_i32") || str_eq_cstr(bn, "atomic_store_i64")) {
                    IrInstr *ins = emit(fn, IR_ATOMIC_STORE);
                    ins->a = arg_slots[0]; ins->b = arg_slots[1]; ins->src_type = vt;
                    return -1;
                }
                if (str_eq_cstr(bn, "atomic_faa_i32") || str_eq_cstr(bn, "atomic_faa_i64")) {
                    int32_t dst = new_slot(fn, vt, false, 0);
                    IrInstr *ins = emit(fn, IR_ATOMIC_FAA);
                    ins->dst = dst; ins->a = arg_slots[0]; ins->b = arg_slots[1]; ins->type = vt; ins->src_type = vt;
                    return dst;
                }
                if (str_eq_cstr(bn, "atomic_cas_i32") || str_eq_cstr(bn, "atomic_cas_i64")) {
                    int32_t dst = new_slot(fn, vt, false, 0);
                    IrInstr *ins = emit(fn, IR_ATOMIC_CAS);
                    ins->dst = dst; ins->a = arg_slots[0]; ins->b = arg_slots[1];
                    ins->args = &arg_slots[2]; ins->arg_count = 1u;
                    ins->type = vt; ins->src_type = vt;
                    return dst;
                }
            }
            const Symbol *sym = &ctx->sema->symbols[e->sym_id];
            int32_t dst = (sym->type->kind != TY_VOID) ? new_slot(fn, sym->type, false, 0) : -1;
            IrOp op = (sym->kind == SYM_EXTERN_FN) ? IR_EXTERN_CALL : IR_CALL;
            IrInstr *ins = emit(fn, op);
            ins->dst = dst;
            ins->type = sym->type;
            ins->sym_index = (sym->kind == SYM_EXTERN_FN) ? ctx->sym_to_ext[sym->id] : ctx->sym_to_fn[sym->id];
            ins->args = arg_slots;
            ins->arg_count = argc;
            return dst;
        }
    }
    return -1;
}

static void lower_block(IrGenCtx *ctx, const Stmt *blk) {
    if (!blk || blk->kind != STMT_BLOCK || ctx->failed) return;
    ctx->scope_depth++;
    uint32_t my_depth = ctx->scope_depth;
    for (size_t i = 0; i < blk->as.block.count; i++) {
        lower_stmt(ctx, blk->as.block.stmts[i]);
        if (ctx->failed) break;
    }
    emit_defers_from(ctx, my_depth, true);
    ctx->scope_depth--;
}

static void lower_match(IrGenCtx *ctx, const Stmt *s) {
    IrFunc *fn = ctx->cur_fn;
    Type *scrut_t = s->as.match_stmt.scrutinee->resolved_type;
    int32_t scrut_raw = lower_expr(ctx, s->as.match_stmt.scrutinee);

    int32_t scrut_base = -1;
    int32_t tag_slot = -1;
    if (scrut_t->kind == TY_ENUM) {
        scrut_base = new_slot(fn, ctx->sema->ty_ptr, false, 0);
        IrInstr *ad = emit(fn, IR_ADDR_OF);
        ad->dst = scrut_base; ad->a = scrut_raw; ad->type = ctx->sema->ty_ptr;

        tag_slot = new_slot(fn, ctx->sema->ty_u32, false, 0);
        IrInstr *ld = emit(fn, IR_LOAD);
        ld->dst = tag_slot; ld->a = scrut_base; ld->type = ctx->sema->ty_u32; ld->src_type = ctx->sema->ty_u32;
    }

    uint32_t lbl_end = new_label(fn);
    for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
        const MatchArm *arm = &s->as.match_stmt.arms[i];
        const Pattern *pat = &arm->pattern;
        uint32_t lbl_next = new_label(fn);

        if (pat->kind != PAT_WILDCARD) {
            int32_t cmp_res = new_slot(fn, ctx->sema->ty_bool, false, 0);
            if (pat->kind == PAT_VARIANT) {
                const EnumVariant *ev = &scrut_t->variants[pat->variant_index];
                int32_t expected_tag = new_slot(fn, ctx->sema->ty_u32, false, 0);
                IrInstr *tc = emit(fn, IR_CONST_INT);
                tc->dst = expected_tag; tc->type = ctx->sema->ty_u32; tc->imm_u64 = (uint64_t)ev->tag;

                IrInstr *cmp = emit(fn, IR_CMP_EQ);
                cmp->dst = cmp_res; cmp->a = tag_slot; cmp->b = expected_tag;
                cmp->type = ctx->sema->ty_bool; cmp->src_type = ctx->sema->ty_u32;
            } else {
                int32_t lit_slot = new_slot(fn, scrut_t, false, 0);
                if (pat->kind == PAT_BOOL) {
                    IrInstr *c = emit(fn, IR_CONST_BOOL);
                    c->dst = lit_slot; c->type = scrut_t; c->imm_u64 = pat->bool_val ? 1u : 0u;
                } else if (pat->kind == PAT_CHAR) {
                    IrInstr *c = emit(fn, IR_CONST_INT);
                    c->dst = lit_slot; c->type = scrut_t; c->imm_u64 = (uint64_t)pat->char_cp;
                } else {
                    uint64_t mag = 0;
                    parse_u64_dec_hex_bin(pat->raw_lit, &mag);
                    IrInstr *c = emit(fn, IR_CONST_INT);
                    c->dst = lit_slot; c->type = scrut_t;
                    c->imm_u64 = pat->is_neg ? ((uint64_t)0 - mag) : mag;
                }
                IrInstr *cmp = emit(fn, IR_CMP_EQ);
                cmp->dst = cmp_res; cmp->a = scrut_raw; cmp->b = lit_slot;
                cmp->type = ctx->sema->ty_bool; cmp->src_type = scrut_t;
            }
            IrInstr *br = emit(fn, IR_JMP_UNLESS);
            br->a = cmp_res; br->label_id = lbl_next;
        }

        if (pat->kind == PAT_VARIANT && pat->binding_count > 0) {
            const EnumVariant *ev = &scrut_t->variants[pat->variant_index];
            for (size_t b = 0; b < pat->binding_count; b++) {
                if (pat->bindings[b].sym_id < 0) continue;
                int32_t pptr = new_slot(fn, ctx->sema->ty_ptr, false, 0);
                IrInstr *fp = emit(fn, IR_FIELD_PTR);
                fp->dst = pptr; fp->a = scrut_base; fp->imm_u64 = (uint64_t)ev->payload_offsets[b]; fp->type = ctx->sema->ty_ptr;

                int32_t bslot = new_slot(fn, ev->payload_types[b], false, 0);
                IrInstr *ld = emit(fn, IR_LOAD);
                ld->dst = bslot; ld->a = pptr; ld->type = ev->payload_types[b]; ld->src_type = ev->payload_types[b];
                ctx->sym_to_slot[pat->bindings[b].sym_id] = bslot;
            }
        }

        if (arm->body) lower_block(ctx, arm->body);
        else if (arm->expr) (void)lower_expr(ctx, arm->expr);

        IrInstr *je = emit(fn, IR_JMP);
        je->label_id = lbl_end;
        IrInstr *ln = emit(fn, IR_LABEL);
        ln->label_id = lbl_next;
    }

    IrInstr *le = emit(fn, IR_LABEL);
    le->label_id = lbl_end;
}

static void lower_for(IrGenCtx *ctx, const Stmt *s) {
    IrFunc *fn = ctx->cur_fn;
    uint32_t lbl_cond = new_label(fn);
    uint32_t lbl_step = new_label(fn);
    uint32_t lbl_end  = new_label(fn);

    Type *var_ty = ctx->sema->symbols[s->as.for_stmt.var_sym_id].type;
    int32_t var_slot = new_slot(fn, var_ty, false, 0);
    ctx->sym_to_slot[s->as.for_stmt.var_sym_id] = var_slot;

    if (ctx->loop_count == ctx->loop_cap) {
        uint32_t new_cap = ctx->loop_cap ? ctx->loop_cap * 2u : 8u;
        LoopTargets *grown = (LoopTargets *)realloc(ctx->loops, new_cap * sizeof(LoopTargets));
        if (!grown) { ctx->failed = true; return; }
        ctx->loops = grown;
        ctx->loop_cap = new_cap;
    }
    ctx->loops[ctx->loop_count].break_label = lbl_end;
    ctx->loops[ctx->loop_count].continue_label = lbl_step;
    ctx->loops[ctx->loop_count].defer_scope = ctx->scope_depth + 1u;
    ctx->loop_count++;

    if (s->as.for_stmt.is_range) {
        int32_t start_s = lower_expr(ctx, s->as.for_stmt.start);
        int32_t end_s   = lower_expr(ctx, s->as.for_stmt.end);
        IrInstr *init = emit(fn, IR_COPY);
        init->dst = var_slot; init->a = start_s; init->type = var_ty;

        IrInstr *lc = emit(fn, IR_LABEL); lc->label_id = lbl_cond;
        int32_t cond = new_slot(fn, ctx->sema->ty_bool, false, 0);
        IrInstr *cmp = emit(fn, s->as.for_stmt.inclusive ? IR_CMP_LE : IR_CMP_LT);
        cmp->dst = cond; cmp->a = var_slot; cmp->b = end_s;
        cmp->type = ctx->sema->ty_bool; cmp->src_type = var_ty;

        IrInstr *br = emit(fn, IR_JMP_UNLESS);
        br->a = cond; br->label_id = lbl_end;

        lower_block(ctx, s->as.for_stmt.body);

        IrInstr *ls = emit(fn, IR_LABEL); ls->label_id = lbl_step;
        int32_t one = new_slot(fn, var_ty, false, 0);
        IrInstr *co = emit(fn, IR_CONST_INT); co->dst = one; co->type = var_ty; co->imm_u64 = 1u;
        IrInstr *inc = emit(fn, IR_ADD);
        inc->dst = var_slot; inc->a = var_slot; inc->b = one; inc->type = var_ty; inc->src_type = var_ty;
        IrInstr *jb = emit(fn, IR_JMP); jb->label_id = lbl_cond;
    } else {
        const Type *it_ty = s->as.for_stmt.start->resolved_type;
        int32_t base = -1;
        int32_t len_s = -1;
        if (it_ty->kind == TY_ARRAY) {
            base = lower_addr_of_lvalue(ctx, s->as.for_stmt.start);
            len_s = new_slot(fn, ctx->sema->ty_usize, false, 0);
            IrInstr *cl = emit(fn, IR_CONST_INT);
            cl->dst = len_s; cl->type = ctx->sema->ty_usize; cl->imm_u64 = (uint64_t)it_ty->array_len;
        } else {
            int32_t sl = lower_expr(ctx, s->as.for_stmt.start);
            base = new_slot(fn, ctx->sema->ty_ptr, false, 0);
            IrInstr *gp = emit(fn, IR_STR_PTR); gp->dst = base; gp->a = sl; gp->type = ctx->sema->ty_ptr;
            len_s = new_slot(fn, ctx->sema->ty_usize, false, 0);
            IrInstr *gl = emit(fn, IR_STR_LEN); gl->dst = len_s; gl->a = sl; gl->type = ctx->sema->ty_usize;
        }

        int32_t idx = new_slot(fn, ctx->sema->ty_usize, false, 0);
        IrInstr *zi = emit(fn, IR_CONST_INT); zi->dst = idx; zi->type = ctx->sema->ty_usize; zi->imm_u64 = 0u;

        IrInstr *lc = emit(fn, IR_LABEL); lc->label_id = lbl_cond;
        int32_t cond = new_slot(fn, ctx->sema->ty_bool, false, 0);
        IrInstr *cmp = emit(fn, IR_CMP_LT);
        cmp->dst = cond; cmp->a = idx; cmp->b = len_s;
        cmp->type = ctx->sema->ty_bool; cmp->src_type = ctx->sema->ty_usize;
        IrInstr *br = emit(fn, IR_JMP_UNLESS); br->a = cond; br->label_id = lbl_end;

        int32_t eptr = new_slot(fn, ctx->sema->ty_ptr, false, 0);
        IrInstr *ip = emit(fn, IR_INDEX_PTR);
        ip->dst = eptr; ip->a = base; ip->b = idx;
        ip->imm_u64 = (uint64_t)var_ty->size; ip->type = ctx->sema->ty_ptr; ip->src_type = ctx->sema->ty_usize;
        IrInstr *ld = emit(fn, IR_LOAD);
        ld->dst = var_slot; ld->a = eptr; ld->type = var_ty; ld->src_type = var_ty;

        lower_block(ctx, s->as.for_stmt.body);

        IrInstr *ls = emit(fn, IR_LABEL); ls->label_id = lbl_step;
        int32_t one = new_slot(fn, ctx->sema->ty_usize, false, 0);
        IrInstr *co = emit(fn, IR_CONST_INT); co->dst = one; co->type = ctx->sema->ty_usize; co->imm_u64 = 1u;
        IrInstr *inc = emit(fn, IR_ADD);
        inc->dst = idx; inc->a = idx; inc->b = one; inc->type = ctx->sema->ty_usize; inc->src_type = ctx->sema->ty_usize;
        IrInstr *jb = emit(fn, IR_JMP); jb->label_id = lbl_cond;
    }

    IrInstr *le = emit(fn, IR_LABEL); le->label_id = lbl_end;
    ctx->loop_count--;
}

static void lower_stmt(IrGenCtx *ctx, const Stmt *s) {
    if (!s || ctx->failed) return;
    IrFunc *fn = ctx->cur_fn;
    if (s->span.line > 0) fn->cur_line = s->span.line;

    switch (s->kind) {
        case STMT_BLOCK:
            lower_block(ctx, s);
            break;
        case STMT_CONST:
            break;
        case STMT_DEFER:
            if (ctx->defer_count == ctx->defer_cap) {
                uint32_t new_cap = ctx->defer_cap ? ctx->defer_cap * 2u : 8u;
                DeferEntry *grown = (DeferEntry *)realloc(ctx->defers, new_cap * sizeof(DeferEntry));
                if (!grown) { ctx->failed = true; return; }
                ctx->defers = grown;
                ctx->defer_cap = new_cap;
            }
            ctx->defers[ctx->defer_count].body = s->as.defer_stmt.body;
            ctx->defers[ctx->defer_count].scope_depth = ctx->scope_depth;
            ctx->defer_count++;
            break;
        case STMT_LET: {
            const Symbol *sym = &ctx->sema->symbols[s->as.let_decl.sym_id];
            StrView ro_blob = str_view("", 0);
            if (try_encode_const_prim_array(s->as.let_decl.init, ctx->mod->arena, &ro_blob)) {
                uint32_t sid = intern_string(ctx, ro_blob);
                if (ctx->cur_fn_body && stmt_only_indexed_read(ctx->cur_fn_body, sym->id)) {
                    ctx->sym_ro_str_id[sym->id] = (int32_t)sid;
                    break;
                }
                int32_t var_slot = new_slot(fn, sym->type, false, 0);
                ctx->sym_to_slot[sym->id] = var_slot;
                emit_ro_array_copy(ctx, var_slot, sym->type, sid);
                break;
            }
            int32_t var_slot = new_slot(fn, sym->type, false, 0);
            ctx->sym_to_slot[sym->id] = var_slot;
            int32_t init_slot = lower_expr(ctx, s->as.let_decl.init);
            if (init_slot >= 0) {
                if (s->as.let_decl.init->kind == EXPR_ARRAY_LIT && fn->instr_count > 0u) {
                    IrInstr *last = &fn->instrs[fn->instr_count - 1u];
                    if (last->op == IR_ZERO_MEM && last->dst == init_slot && fn->slots[init_slot].type == sym->type) {
                        last->dst = var_slot;
                        break;
                    }
                }
                IrInstr *cp = emit(fn, IR_COPY);
                cp->dst = var_slot; cp->a = init_slot; cp->type = sym->type;
            }
            break;
        }
        case STMT_RETURN: {
            /* Evaluate return expression BEFORE executing LIFO defers (e.g. defer CloseHandle). */
            int32_t val = s->as.ret.value ? lower_expr(ctx, s->as.ret.value) : -1;
            emit_defers_from(ctx, 1u, false);
            IrInstr *ret = emit(fn, IR_RET);
            ret->a = val; ret->type = fn->ret_type;
            break;
        }
        case STMT_IF: {
            int32_t cond = lower_expr(ctx, s->as.if_stmt.cond);
            uint32_t lbl_else = new_label(fn);
            uint32_t lbl_end = s->as.if_stmt.else_blk ? new_label(fn) : lbl_else;

            IrInstr *br = emit(fn, IR_JMP_UNLESS);
            br->a = cond; br->label_id = lbl_else;

            lower_block(ctx, s->as.if_stmt.then_blk);
            if (s->as.if_stmt.else_blk) {
                IrInstr *jmp = emit(fn, IR_JMP); jmp->label_id = lbl_end;
                IrInstr *l_else = emit(fn, IR_LABEL); l_else->label_id = lbl_else;
                lower_stmt(ctx, s->as.if_stmt.else_blk);
            }
            IrInstr *l_end = emit(fn, IR_LABEL); l_end->label_id = lbl_end;
            break;
        }
        case STMT_MATCH:
            lower_match(ctx, s);
            break;
        case STMT_WHILE: {
            uint32_t lbl_cond = new_label(fn);
            uint32_t lbl_end = new_label(fn);
            if (ctx->loop_count == ctx->loop_cap) {
                uint32_t new_cap = ctx->loop_cap ? ctx->loop_cap * 2u : 8u;
                LoopTargets *grown = (LoopTargets *)realloc(ctx->loops, new_cap * sizeof(LoopTargets));
                if (!grown) { ctx->failed = true; return; }
                ctx->loops = grown;
                ctx->loop_cap = new_cap;
            }
            ctx->loops[ctx->loop_count].break_label = lbl_end;
            ctx->loops[ctx->loop_count].continue_label = lbl_cond;
            ctx->loops[ctx->loop_count].defer_scope = ctx->scope_depth + 1u;
            ctx->loop_count++;

            IrInstr *l_cond = emit(fn, IR_LABEL); l_cond->label_id = lbl_cond;
            int32_t cond = lower_expr(ctx, s->as.while_stmt.cond);
            IrInstr *br = emit(fn, IR_JMP_UNLESS); br->a = cond; br->label_id = lbl_end;
            lower_block(ctx, s->as.while_stmt.body);
            IrInstr *back = emit(fn, IR_JMP); back->label_id = lbl_cond;
            IrInstr *l_end = emit(fn, IR_LABEL); l_end->label_id = lbl_end;
            ctx->loop_count--;
            break;
        }
        case STMT_FOR:
            lower_for(ctx, s);
            break;
        case STMT_ASM: {
            IrInstr *ins = emit(fn, IR_ASM);
            ins->raw_asm = s->as.asm_stmt.raw_asm;
            break;
        }
        case STMT_BREAK: {
            LoopTargets lt = ctx->loops[ctx->loop_count - 1u];
            emit_defers_from(ctx, lt.defer_scope, false);
            IrInstr *jmp = emit(fn, IR_JMP); jmp->label_id = lt.break_label;
            break;
        }
        case STMT_CONTINUE: {
            LoopTargets lt = ctx->loops[ctx->loop_count - 1u];
            emit_defers_from(ctx, lt.defer_scope, false);
            IrInstr *jmp = emit(fn, IR_JMP); jmp->label_id = lt.continue_label;
            break;
        }
        case STMT_ASSIGN: {
            if (s->as.assign.ui_widget_id >= 0) {
                int32_t sv = lower_expr(ctx, s->as.assign.value);
                IrInstr *ui_op = emit(fn, s->as.assign.ui_is_value ? IR_UI_SET_VALUE : IR_UI_SET_TEXT);
                ui_op->a = sv;
                ui_op->imm_u64 = (uint64_t)s->as.assign.ui_widget_id;
                IrInstr *dirty = emit(fn, IR_UI_MARK_DIRTY);
                dirty->imm_u64 = (uint64_t)s->as.assign.ui_widget_id;
                break;
            }
            const Expr *target = s->as.assign.target;
            if (s->as.assign.op == TOK_ASSIGN) {
                if (target->kind == EXPR_IDENT && target->sym_id >= 0) {
                    int32_t rhs = lower_expr(ctx, s->as.assign.value);
                    if (ctx->sema->symbols[target->sym_id].kind == SYM_STATE) {
                        IrInstr *sg = emit(fn, IR_STORE_GLOBAL);
                        sg->a = rhs; sg->sym_index = (uint32_t)ctx->sym_to_global[target->sym_id];
                        sg->src_type = target->resolved_type;
                    } else {
                        IrInstr *cp = emit(fn, IR_COPY);
                        cp->dst = ctx->sym_to_slot[target->sym_id]; cp->a = rhs; cp->type = target->resolved_type;
                    }
                } else {
                    int32_t addr = lower_addr_of_lvalue(ctx, target);
                    int32_t rhs = lower_expr(ctx, s->as.assign.value);
                    IrInstr *st = emit(fn, IR_STORE);
                    st->a = addr; st->b = rhs; st->src_type = target->resolved_type;
                }
            } else {
                int32_t addr = lower_addr_of_lvalue(ctx, target);
                int32_t cur_val = new_slot(fn, target->resolved_type, false, 0);
                IrInstr *ld = emit(fn, IR_LOAD);
                ld->dst = cur_val; ld->a = addr; ld->type = target->resolved_type; ld->src_type = target->resolved_type;

                int32_t rhs = lower_expr(ctx, s->as.assign.value);
                int32_t next_val = new_slot(fn, target->resolved_type, false, 0);
                IrInstr *bin = emit(fn, map_compound_assign_op(s->as.assign.op, type_is_float(target->resolved_type)));
                bin->dst = next_val; bin->a = cur_val; bin->b = rhs;
                bin->type = target->resolved_type; bin->src_type = target->resolved_type;

                IrInstr *st = emit(fn, IR_STORE);
                st->a = addr; st->b = next_val; st->src_type = target->resolved_type;
            }
            break;
        }
        case STMT_EXPR:
            (void)lower_expr(ctx, s->as.expr_stmt.expr);
            break;
    }
}

bool ir_generate_with_ui_ex(
    const Program *program,
    const SemaResult *sema,
    const CziDoc *ui_doc,
    bool safe_mode,
    StrView source_text,
    DiagList *diags,
    IrModule *out_mod
) {
    memset(out_mod, 0, sizeof(*out_mod));
    out_mod->arena = program->arena;
    out_mod->main_func_index = -1;
    out_mod->ui_doc = ui_doc;

    uint32_t fn_count = 0;
    uint32_t global_count = 0;
    for (size_t i = 0; i < program->decl_count; i++) {
        if (program->decls[i]->kind == DECL_FN || program->decls[i]->kind == DECL_EVENT) fn_count++;
        else if (program->decls[i]->kind == DECL_STATE) global_count++;
    }
    if (fn_count > 0) {
        out_mod->funcs = (IrFunc *)calloc(fn_count, sizeof(IrFunc));
        out_mod->func_count = fn_count;
    }
    if (global_count > 0) {
        out_mod->globals = (IrGlobal *)calloc(global_count, sizeof(IrGlobal));
        out_mod->global_count = global_count;
    }

    IrGenCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.mod = out_mod;
    ctx.sema = sema;
    ctx.source_text = source_text;
    ctx.diags = diags;
    ctx.safe_mode = safe_mode;
    ctx.sym_to_slot = (int32_t *)calloc(sema->symbol_count ? sema->symbol_count : 1u, sizeof(int32_t));
    ctx.sym_ro_str_id = (int32_t *)calloc(sema->symbol_count ? sema->symbol_count : 1u, sizeof(int32_t));
    ctx.sym_to_global = (int32_t *)calloc(sema->symbol_count ? sema->symbol_count : 1u, sizeof(int32_t));
    ctx.sym_to_fn = (uint32_t *)calloc(sema->symbol_count ? sema->symbol_count : 1u, sizeof(uint32_t));
    ctx.sym_to_ext = (uint32_t *)calloc(sema->symbol_count ? sema->symbol_count : 1u, sizeof(uint32_t));
    for (size_t i = 0; i < sema->symbol_count; i++) {
        ctx.sym_to_slot[i] = -1;
        ctx.sym_ro_str_id[i] = -1;
        ctx.sym_to_global[i] = -1;
    }

    StrView entry_file = str_view("", 0);
    for (size_t i = 0; i < program->decl_count; i++) {
        const Decl *d = program->decls[i];
        if (d->kind == DECL_FN && d->sym_id == sema->main_sym_id && d->span.file.len > 0) {
            entry_file = d->span.file;
            break;
        }
    }

    uint32_t fn_idx = 0;
    uint32_t gl_idx = 0;
    for (size_t i = 0; i < program->decl_count; i++) {
        const Decl *d = program->decls[i];
        if (d->kind == DECL_EVENT) {
            IrFunc *fn = &out_mod->funcs[fn_idx++];
            fn->name = d->name;
            fn->ret_type = sema->ty_void;
            fn->is_event = true;
            fn->is_exported = true;
            fn->event_widget_id = d->as.event_decl.resolved_widget_id;
            continue;
        }
        if (d->kind == DECL_STRUCT || d->kind == DECL_ENUM || d->kind == DECL_USE || d->sym_id < 0) continue;
        const Symbol *sym = &sema->symbols[d->sym_id];
        if (d->kind == DECL_STATE) {
            IrGlobal *g = &out_mod->globals[gl_idx];
            g->id = gl_idx;
            g->type = sym->type;
            if (sym->type->kind == TY_BOOL) g->init_u64 = sym->const_bool ? 1u : 0u;
            else if (type_is_float(sym->type)) memcpy(&g->init_u64, &sym->const_f64, sizeof(g->init_u64));
            else g->init_u64 = sym->const_is_neg ? ((uint64_t)0 - sym->const_u64) : sym->const_u64;
            ctx.sym_to_global[sym->id] = (int32_t)gl_idx;
            gl_idx++;
        } else if (d->kind == DECL_EXTERN_FN) {
            if (sym->type->kind == TY_STR) {
                diag_error(diags, 53, d->span, source_text,
                           "fungsi extern tidak boleh mengembalikan tipe Cz 'str'");
                ctx.failed = true;
            }
            for (size_t p = 0; p < sym->param_count; p++) {
                if (sym->param_types[p]->kind == TY_STR) {
                    diag_error(diags, 53, d->span, source_text,
                               "fungsi extern tidak boleh menerima tipe Cz 'str' secara langsung");
                    ctx.failed = true;
                }
            }
            ctx.sym_to_ext[sym->id] = register_extern(&ctx, sym);
        } else if (d->kind == DECL_FN) {
            IrFunc *fn = &out_mod->funcs[fn_idx];
            fn->name = d->name;
            fn->ret_type = sym->type;
            fn->param_count = (uint32_t)d->as.fn_decl.param_count;
            fn->is_main = (sym->id == sema->main_sym_id);
            fn->is_exported = fn->is_main || (entry_file.len == 0) ||
                              (d->span.file.len > 0 && str_eq(d->span.file, entry_file));
            if (fn->is_main) {
                out_mod->main_func_index = (int32_t)fn_idx;
                if (d->span.file.len > 0) out_mod->source_file = d->span.file;
            }
            ctx.sym_to_fn[sym->id] = fn_idx;
            fn_idx++;
        }
    }

    if (out_mod->main_func_index >= 0 || out_mod->ui_doc != NULL) {
        Symbol exit_sym;
        memset(&exit_sym, 0, sizeof(exit_sym));
        exit_sym.lib_name = str_from_cstr("kernel32.dll");
        exit_sym.name = str_from_cstr("ExitProcess");
        exit_sym.type = sema->ty_void;
        exit_sym.param_count = 1u;
        Type **pt = (Type **)arena_alloc(out_mod->arena, sizeof(Type *), 8u);
        pt[0] = sema->ty_u32;
        exit_sym.param_types = pt;
        (void)register_extern(&ctx, &exit_sym);
    }

    fn_idx = 0;
    for (size_t i = 0; i < program->decl_count && !ctx.failed; i++) {
        const Decl *d = program->decls[i];
        if (d->kind != DECL_FN && d->kind != DECL_EVENT) continue;
        IrFunc *fn = &out_mod->funcs[fn_idx++];
        fn->cur_line = d->span.line;
        ctx.cur_fn = fn;
        ctx.defer_count = 0;
        ctx.scope_depth = 0;
        ctx.loop_count = 0;

        if (d->kind == DECL_FN) {
            ctx.cur_fn_body = d->as.fn_decl.body;
            for (size_t p = 0; p < d->as.fn_decl.param_count; p++) {
                const Param *param = &d->as.fn_decl.params[p];
                const Symbol *psym = &sema->symbols[param->sym_id];
                int32_t slot = new_slot(fn, psym->type, true, (uint32_t)p);
                ctx.sym_to_slot[psym->id] = slot;
            }
            lower_block(&ctx, d->as.fn_decl.body);
        } else {
            ctx.cur_fn_body = d->as.event_decl.body;
            lower_block(&ctx, d->as.event_decl.body);
        }

        if (fn->ret_type->kind == TY_VOID) {
            if (fn->instr_count == 0 || fn->instrs[fn->instr_count - 1u].op != IR_RET) {
                IrInstr *ret = emit(fn, IR_RET);
                ret->a = -1; ret->type = fn->ret_type;
            }
        }
    }

    free(ctx.sym_to_slot);
    free(ctx.sym_ro_str_id);
    free(ctx.sym_to_global);
    free(ctx.sym_to_fn);
    free(ctx.sym_to_ext);
    free(ctx.loops);
    free(ctx.defers);

    if (ctx.failed) {
        ir_module_destroy(out_mod);
        return false;
    }
    return true;
}

bool ir_generate_with_ui(
    const Program *program,
    const SemaResult *sema,
    const CziDoc *ui_doc,
    StrView source_text,
    DiagList *diags,
    IrModule *out_mod
) {
    return ir_generate_with_ui_ex(program, sema, ui_doc, false, source_text, diags, out_mod);
}

bool ir_generate(
    const Program *program,
    const SemaResult *sema,
    StrView source_text,
    DiagList *diags,
    IrModule *out_mod
) {
    return ir_generate_with_ui(program, sema, NULL, source_text, diags, out_mod);
}
