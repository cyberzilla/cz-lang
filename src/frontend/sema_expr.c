#include "sema_internal.h"

#include <stdlib.h>
#include <string.h>

bool sema_parse_u64_literal(StrView raw, uint64_t *out_val) {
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
        if (d >= base || acc > (UINT64_MAX - d) / base) return false;
        acc = acc * base + d;
    }
    *out_val = acc;
    return true;
}

bool sema_parse_f64_literal(StrView raw, double *out_val) {
    char buf[128];
    size_t j = 0;
    for (size_t i = 0; i < raw.len && j < sizeof(buf) - 1u; i++) {
        if (raw.data[i] != '_') buf[j++] = raw.data[i];
    }
    buf[j] = '\0';
    char *end = NULL;
    double v = strtod(buf, &end);
    if (!end || *end != '\0') return false;
    *out_val = v;
    return true;
}

static bool int_fits_type(uint64_t mag, bool is_neg, const Type *t) {
    switch (t->kind) {
        case TY_U8:    return !is_neg && mag <= UINT8_MAX;
        case TY_U16:   return !is_neg && mag <= UINT16_MAX;
        case TY_U32:   return !is_neg && mag <= UINT32_MAX;
        case TY_U64:
        case TY_USIZE: return !is_neg;
        case TY_I8:    return is_neg ? (mag <= (uint64_t)INT8_MAX + 1u)  : (mag <= (uint64_t)INT8_MAX);
        case TY_I16:   return is_neg ? (mag <= (uint64_t)INT16_MAX + 1u) : (mag <= (uint64_t)INT16_MAX);
        case TY_I32:   return is_neg ? (mag <= (uint64_t)INT32_MAX + 1u) : (mag <= (uint64_t)INT32_MAX);
        case TY_I64:
        case TY_ISIZE: return is_neg ? (mag <= (uint64_t)INT64_MAX + 1u) : (mag <= (uint64_t)INT64_MAX);
        default:       return false;
    }
}

bool sema_check_int_range(SemaCtx *ctx, StrView raw, bool is_neg, Type *target, SourceSpan span, uint64_t *out_mag) {
    uint64_t mag = 0;
    if (!sema_parse_u64_literal(raw, &mag)) {
        diag_error(ctx->diags, 28, span, ctx->source_text, "literal integer melebihi kapasitas 64-bit");
        return false;
    }
    if (!int_fits_type(mag, is_neg, target)) {
        diag_error(ctx->diags, 28, span, ctx->source_text,
                   "literal integer di luar rentang tipe '%s'", type_debug_name(target, NULL));
        return false;
    }
    if (out_mag) *out_mag = mag;
    return true;
}

static bool is_untyped_int_expr(const Expr *e) {
    if (!e) return false;
    if (e->kind == EXPR_INT) return true;
    return e->kind == EXPR_UNARY && e->as.unary.op == TOK_MINUS &&
           e->as.unary.operand && e->as.unary.operand->kind == EXPR_INT;
}

static bool is_untyped_float_expr(const Expr *e) {
    if (!e) return false;
    if (e->kind == EXPR_FLOAT) return true;
    return e->kind == EXPR_UNARY && e->as.unary.op == TOK_MINUS &&
           e->as.unary.operand && e->as.unary.operand->kind == EXPR_FLOAT;
}

static bool cast_allowed(const Type *src, const Type *dst) {
    if (!src || !dst) return false;
    if (src->kind == TY_ERROR || dst->kind == TY_ERROR) return true;
    if (type_eq(src, dst)) return true;
    if (type_is_int(src) && type_is_int(dst)) return true;
    if (type_is_float(src) && type_is_float(dst)) return true;
    if (type_is_int(src) && type_is_float(dst)) return true;
    if (type_is_float(src) && type_is_int(dst)) return true;
    if (src->kind == TY_BOOL && type_is_int(dst)) return true;
    if (type_is_ptr(src) && type_is_ptr(dst)) return true;
    if (src->kind == TY_NULL && type_is_ptr(dst)) return true;
    if (type_is_int(src) && type_is_ptr(dst)) return true;
    if (type_is_ptr(src) && type_is_int(dst)) return true;
    return false;
}

Type *sema_check_expr(SemaCtx *ctx, Expr *e, Type *expected);

bool sema_is_lvalue(const SemaCtx *ctx, const Expr *e, bool *out_mutable) {
    if (!e) return false;
    if (e->kind == EXPR_IDENT && e->sym_id >= 0) {
        const Symbol *sym = &ctx->res->symbols[e->sym_id];
        if (sym->kind == SYM_VAR || sym->kind == SYM_PARAM || sym->kind == SYM_STATE) { *out_mutable = sym->is_mut; return true; }
        return false;
    }
    if (e->kind == EXPR_UNARY && e->as.unary.op == TOK_STAR) { *out_mutable = true; return true; }
    if (e->kind == EXPR_FIELD && e->as.field.object && e->as.field.object->resolved_type) {
        const Type *ot = e->as.field.object->resolved_type;
        if (ot->kind == TY_STRUCT) {
            return sema_is_lvalue(ctx, e->as.field.object, out_mutable);
        }
        /* Auto-deref `*Struct.field` behaves like `*p` (mutable pointer write). */
        if (ot->kind == TY_TYPED_PTR && ot->elem && ot->elem->kind == TY_STRUCT) {
            *out_mutable = true;
            return true;
        }
    }
    if (e->kind == EXPR_INDEX && e->as.index.object && e->as.index.object->resolved_type) {
        TypeKind ik = e->as.index.object->resolved_type->kind;
        if (ik == TY_SLICE || ik == TY_TYPED_PTR) { *out_mutable = true; return true; }
        if (ik == TY_ARRAY) {
            return sema_is_lvalue(ctx, e->as.index.object, out_mutable);
        }
    }
    return false;
}

static Type *check_enum_ctor_call(SemaCtx *ctx, Expr *e, Type *et, int32_t vidx) {
    const EnumVariant *ev = &et->variants[vidx];
    e->as.call.is_enum_ctor = true;
    e->variant_index = vidx;
    if (e->as.call.arg_count != ev->payload_count) {
        diag_error(ctx->diags, 24, e->span, ctx->source_text,
                   "jumlah payload varian '%.*s' tidak cocok: mengharapkan %u, ditemukan %zu",
                   (int)ev->name.len, ev->name.data, ev->payload_count, e->as.call.arg_count);
    }
    size_t n = e->as.call.arg_count < ev->payload_count ? e->as.call.arg_count : ev->payload_count;
    for (size_t i = 0; i < e->as.call.arg_count; i++) {
        Type *exp = (i < n) ? ev->payload_types[i] : NULL;
        Type *act = sema_check_expr(ctx, e->as.call.args[i].value, exp);
        if (exp && !sema_type_assignable(exp, act)) {
            StrBuf b1, b2;
            strbuf_init(&b1); strbuf_init(&b2);
            diag_error(ctx->diags, 21, e->as.call.args[i].span, ctx->source_text,
                       "tipe payload varian '%.*s' tidak cocok: mengharapkan '%s', ditemukan '%s'",
                       (int)ev->name.len, ev->name.data,
                       type_debug_name(exp, &b1), type_debug_name(act, &b2));
            strbuf_destroy(&b1); strbuf_destroy(&b2);
        }
    }
    return et;
}

static Type *check_call(SemaCtx *ctx, Expr *e, Type *expected) {
    Expr *callee = e->as.call.callee;
    if (!callee) return ctx->res->ty_error;

    if (callee->kind == EXPR_IDENT) {
        StrView bn = callee->as.ident.name;
        bool is_i32 = str_eq_cstr(bn, "atomic_load_i32") || str_eq_cstr(bn, "atomic_store_i32") ||
                      str_eq_cstr(bn, "atomic_cas_i32") || str_eq_cstr(bn, "atomic_faa_i32");
        bool is_i64 = str_eq_cstr(bn, "atomic_load_i64") || str_eq_cstr(bn, "atomic_store_i64") ||
                      str_eq_cstr(bn, "atomic_cas_i64") || str_eq_cstr(bn, "atomic_faa_i64");
        if (str_eq_cstr(bn, "fn_addr")) {
            if (e->as.call.arg_count != 1u || !e->as.call.args[0].value ||
                e->as.call.args[0].value->kind != EXPR_IDENT) {
                diag_error(ctx->diags, 24, e->span, ctx->source_text,
                           "fn_addr() membutuhkan tepat 1 argumen nama fungsi");
                return ctx->res->ty_error;
            }
            Expr *arg = e->as.call.args[0].value;
            int32_t fsym = sema_scope_lookup(ctx, arg->as.ident.name);
            if (fsym < 0 || ctx->res->symbols[fsym].kind != SYM_FN) {
                diag_error(ctx->diags, 20, arg->span, ctx->source_text,
                           "fungsi '%.*s' tidak ditemukan untuk fn_addr()",
                           (int)arg->as.ident.name.len, arg->as.ident.name.data);
                return ctx->res->ty_error;
            }
            ctx->res->symbols[fsym].is_used = true;
            arg->sym_id = fsym;
            e->sym_id = -1;
            return ctx->res->ty_ptr;
        }
        if (str_eq_cstr(bn, "call_ptr")) {
            if (e->as.call.arg_count < 1u || e->as.call.arg_count > 11u) {
                diag_error(ctx->diags, 24, e->span, ctx->source_text,
                           "call_ptr() membutuhkan 1..11 argumen (fn_ptr + 0..10 arg)");
                return ctx->res->ty_error;
            }
            Type *ft = sema_check_expr(ctx, e->as.call.args[0].value, ctx->res->ty_ptr);
            if (!type_is_ptr(ft) && !type_is_int(ft)) {
                diag_error(ctx->diags, 22, e->as.call.args[0].value->span, ctx->source_text,
                           "argumen pertama call_ptr() harus berupa pointer fungsi");
                return ctx->res->ty_error;
            }
            for (size_t i = 1u; i < e->as.call.arg_count; i++) {
                Type *at = sema_check_expr(ctx, e->as.call.args[i].value, NULL);
                if (at->kind == TY_STRUCT || at->kind == TY_ENUM || at->kind == TY_ARRAY || at->kind == TY_STR || type_is_float(at)) {
                    diag_error(ctx->diags, 22, e->as.call.args[i].value->span, ctx->source_text,
                               "call_ptr() hanya mendukung argumen skalar integer/bool/pointer");
                    return ctx->res->ty_error;
                }
            }
            e->sym_id = -1;
            return ctx->res->ty_i64;
        }
        if (str_eq_cstr(bn, "atomic_fence")) {
            if (e->as.call.arg_count != 0u) {
                diag_error(ctx->diags, 24, e->span, ctx->source_text, "atomic_fence() tidak menerima argumen");
                return ctx->res->ty_error;
            }
            e->sym_id = -1;
            return ctx->res->ty_void;
        }
        if (str_eq_cstr(bn, "hw_dot_f32") || str_eq_cstr(bn, "hw_dot_f64") || str_eq_cstr(bn, "hw_blend_premul")) {
            if (e->as.call.arg_count != 3u) {
                diag_error(ctx->diags, 24, e->span, ctx->source_text,
                           "'%.*s' membutuhkan tepat 3 argumen (ptr_a, ptr_b, count)", (int)bn.len, bn.data);
                return ctx->res->ty_error;
            }
            bool is_f32 = str_eq_cstr(bn, "hw_dot_f32");
            bool is_f64 = str_eq_cstr(bn, "hw_dot_f64");
            Type *elem_t = is_f32 ? ctx->res->ty_f32 : (is_f64 ? ctx->res->ty_f64 : ctx->res->ty_u32);
            Type *pt = sema_make_ptr_type(ctx, elem_t);
            Type *a0 = sema_check_expr(ctx, e->as.call.args[0].value, pt);
            Type *a1 = sema_check_expr(ctx, e->as.call.args[1].value, pt);
            Type *a2 = sema_check_expr(ctx, e->as.call.args[2].value, ctx->res->ty_usize);
            if ((a0->kind != TY_ERROR && !sema_type_assignable(pt, a0)) ||
                (a1->kind != TY_ERROR && !sema_type_assignable(pt, a1))) {
                diag_error(ctx->diags, 21, e->span, ctx->source_text,
                           "argumen pointer '%.*s' tidak cocok", (int)bn.len, bn.data);
                return ctx->res->ty_error;
            }
            if (a2->kind != TY_ERROR && !type_is_int(a2)) {
                diag_error(ctx->diags, 21, e->as.call.args[2].span, ctx->source_text,
                           "argumen count pada '%.*s' harus integer", (int)bn.len, bn.data);
                return ctx->res->ty_error;
            }
            e->sym_id = -1;
            return is_f32 ? ctx->res->ty_f32 : (is_f64 ? ctx->res->ty_f64 : ctx->res->ty_void);
        }
        if (is_i32 || is_i64) {
            Type *vt = is_i32 ? ctx->res->ty_i32 : ctx->res->ty_i64;
            Type *pt = sema_make_ptr_type(ctx, vt);
            size_t need = 1u;
            bool ret_void = false;
            if (str_eq_cstr(bn, "atomic_store_i32") || str_eq_cstr(bn, "atomic_store_i64")) { need = 2u; ret_void = true; }
            else if (str_eq_cstr(bn, "atomic_faa_i32") || str_eq_cstr(bn, "atomic_faa_i64")) { need = 2u; }
            else if (str_eq_cstr(bn, "atomic_cas_i32") || str_eq_cstr(bn, "atomic_cas_i64")) { need = 3u; }
            if (e->as.call.arg_count != need) {
                diag_error(ctx->diags, 24, e->span, ctx->source_text,
                           "jumlah argumen '%.*s' harus %zu", (int)bn.len, bn.data, need);
                return ctx->res->ty_error;
            }
            Type *a0 = sema_check_expr(ctx, e->as.call.args[0].value, pt);
            if (a0->kind != TY_ERROR && !sema_type_assignable(pt, a0)) {
                diag_error(ctx->diags, 21, e->as.call.args[0].span, ctx->source_text,
                           "argumen pertama '%.*s' harus pointer '%s'", (int)bn.len, bn.data, is_i32 ? "*i32" : "*i64");
                return ctx->res->ty_error;
            }
            for (size_t k = 1u; k < need; k++) {
                Type *ak = sema_check_expr(ctx, e->as.call.args[k].value, vt);
                if (ak->kind != TY_ERROR && !sema_type_assignable(vt, ak)) {
                    diag_error(ctx->diags, 21, e->as.call.args[k].span, ctx->source_text,
                               "argumen '%.*s' tidak cocok dengan tipe '%s'", (int)bn.len, bn.data, is_i32 ? "i32" : "i64");
                    return ctx->res->ty_error;
                }
            }
            e->sym_id = -1;
            return ret_void ? ctx->res->ty_void : vt;
        }
    }

    /* Note: module-prefixed calls (e.g. fs.open) resolve seamlessly via global scope. */
    if (callee->kind == EXPR_FIELD && callee->as.field.object &&
        callee->as.field.object->kind == EXPR_IDENT) {
        int32_t tsym = sema_scope_lookup_local(ctx->global, callee->as.field.object->as.ident.name);
        if (tsym >= 0 && ctx->res->symbols[tsym].kind == SYM_TYPE &&
            ctx->res->symbols[tsym].type->kind == TY_ENUM) {
            Type *et = ctx->res->symbols[tsym].type;
            int32_t vidx = sema_find_enum_variant(et, callee->as.field.field);
            if (vidx < 0) {
                diag_error(ctx->diags, 20, callee->span, ctx->source_text,
                           "varian '%.*s' tidak ditemukan pada enum '%.*s'",
                           (int)callee->as.field.field.len, callee->as.field.field.data,
                           (int)et->name.len, et->name.data);
                return ctx->res->ty_error;
            }
            return check_enum_ctor_call(ctx, e, et, vidx);
        }
        /* Check module alias call (e.g. sensor.baca_paket -> baca_paket). */
        for (size_t i = 0; i < ctx->program->decl_count; i++) {
            const Decl *d = ctx->program->decls[i];
            if (d->kind == DECL_USE && !d->as.use_decl.is_ui &&
                str_eq(d->as.use_decl.alias, callee->as.field.object->as.ident.name)) {
                int32_t fn_id = sema_scope_lookup_local(ctx->global, callee->as.field.field);
                if (fn_id >= 0) {
                    const Symbol *fs = &ctx->res->symbols[fn_id];
                    if (fs->kind == SYM_FN || fs->kind == SYM_EXTERN_FN) {
                        callee->sym_id = fn_id;
                        callee->resolved_type = fs->type;
                        e->sym_id = fn_id;
                        ctx->res->symbols[fn_id].is_used = true;
                        if (e->as.call.arg_count != fs->param_count) {
                            diag_error(ctx->diags, 24, e->span, ctx->source_text,
                                       "jumlah argumen '%.*s' tidak cocok: mengharapkan %zu, ditemukan %zu",
                                       (int)fs->name.len, fs->name.data, fs->param_count, e->as.call.arg_count);
                        }
                        size_t n = e->as.call.arg_count < fs->param_count ? e->as.call.arg_count : fs->param_count;
                        for (size_t ai = 0; ai < e->as.call.arg_count; ai++) {
                            Type *exp = (ai < n) ? fs->param_types[ai] : NULL;
                            Type *act = sema_check_expr(ctx, e->as.call.args[ai].value, exp);
                            if (exp && !sema_type_assignable(exp, act)) {
                                StrBuf b1, b2; strbuf_init(&b1); strbuf_init(&b2);
                                diag_error(ctx->diags, 21, e->as.call.args[ai].span, ctx->source_text,
                                           "tipe argumen tidak cocok: mengharapkan '%s', ditemukan '%s'",
                                           type_debug_name(exp, &b1), type_debug_name(act, &b2));
                                strbuf_destroy(&b1); strbuf_destroy(&b2);
                            }
                        }
                        return fs->type;
                    }
                }
                break;
            }
        }
    }

    if (callee->kind != EXPR_IDENT) {
        diag_error(ctx->diags, 29, e->span, ctx->source_text,
                   "hanya pemanggilan nama fungsi atau konstruktor enum yang didukung");
        return ctx->res->ty_error;
    }

    StrView name = callee->as.ident.name;

    /* Built-in Ok/Err/Some constructors using expected enum type */
    if (str_eq_cstr(name, "Ok") || str_eq_cstr(name, "Err")) {
        if (!expected || expected->kind != TY_ENUM || expected->enum_builtin != 2u) {
            diag_error(ctx->diags, 21, e->span, ctx->source_text,
                       "konstruktor '%.*s(...)' membutuhkan konteks tipe Result<T, E>",
                       (int)name.len, name.data);
            return ctx->res->ty_error;
        }
        int32_t vidx = str_eq_cstr(name, "Ok") ? 0 : 1;
        return check_enum_ctor_call(ctx, e, expected, vidx);
    }
    if (str_eq_cstr(name, "Some")) {
        if (!expected || expected->kind != TY_ENUM || expected->enum_builtin != 1u) {
            diag_error(ctx->diags, 21, e->span, ctx->source_text,
                       "konstruktor 'Some(...)' membutuhkan konteks tipe Option<T> atau ?T");
            return ctx->res->ty_error;
        }
        return check_enum_ctor_call(ctx, e, expected, 1);
    }

    int32_t sym_id = sema_scope_lookup(ctx, name);
    if (sym_id < 0) {
        diag_error(ctx->diags, 20, callee->span, ctx->source_text,
                   "fungsi '%.*s' tidak dideklarasikan", (int)name.len, name.data);
        return ctx->res->ty_error;
    }

    Symbol *sym = &ctx->res->symbols[sym_id];
    if (sym->kind != SYM_FN && sym->kind != SYM_EXTERN_FN) {
        diag_error(ctx->diags, 29, callee->span, ctx->source_text,
                   "'%.*s' bukan fungsi", (int)sym->name.len, sym->name.data);
        return ctx->res->ty_error;
    }

    callee->sym_id = sym_id;
    callee->resolved_type = sym->type;
    e->sym_id = sym_id;
    sym->is_used = true;

    if (e->as.call.arg_count != sym->param_count) {
        diag_error(ctx->diags, 24, e->span, ctx->source_text,
                   "jumlah argumen '%.*s' tidak cocok: mengharapkan %zu, ditemukan %zu",
                   (int)sym->name.len, sym->name.data, sym->param_count, e->as.call.arg_count);
    }

    /* Reorder named arguments in-place to match declaration parameter order. */
    bool has_named = false;
    for (size_t i = 0; i < e->as.call.arg_count; i++) {
        if (e->as.call.args[i].name.len > 0) { has_named = true; break; }
    }
    if (has_named && sym->param_names && e->as.call.arg_count == sym->param_count) {
        CallArg *reordered = (CallArg *)arena_alloc_zero(ctx->program->arena, sym->param_count * sizeof(CallArg), 8u);
        bool *filled = (bool *)calloc(sym->param_count ? sym->param_count : 1u, sizeof(bool));
        bool seen_named = false;
        bool map_ok = (reordered != NULL && filled != NULL);
        for (size_t i = 0; map_ok && i < e->as.call.arg_count; i++) {
            CallArg *arg = &e->as.call.args[i];
            size_t slot = sym->param_count;
            if (arg->name.len == 0) {
                if (seen_named) {
                    diag_error(ctx->diags, 24, arg->span, ctx->source_text,
                               "argumen posisional tidak boleh muncul setelah argumen bernama");
                    map_ok = false;
                    break;
                }
                slot = i;
            } else {
                seen_named = true;
                for (size_t p = 0; p < sym->param_count; p++) {
                    if (str_eq(sym->param_names[p], arg->name)) { slot = p; break; }
                }
                if (slot >= sym->param_count) {
                    diag_error(ctx->diags, 24, arg->span, ctx->source_text,
                               "nama parameter '%.*s' tidak ditemukan pada '%.*s'",
                               (int)arg->name.len, arg->name.data, (int)sym->name.len, sym->name.data);
                    map_ok = false;
                    break;
                }
            }
            if (filled[slot]) {
                diag_error(ctx->diags, 24, arg->span, ctx->source_text,
                           "argumen untuk parameter '%.*s' diberikan lebih dari sekali",
                           (int)sym->param_names[slot].len, sym->param_names[slot].data);
                map_ok = false;
                break;
            }
            filled[slot] = true;
            reordered[slot] = *arg;
            reordered[slot].name = str_view("", 0);
        }
        if (map_ok) {
            memcpy(e->as.call.args, reordered, sym->param_count * sizeof(CallArg));
        }
        free(filled);
    }

    size_t n = e->as.call.arg_count < sym->param_count ? e->as.call.arg_count : sym->param_count;
    for (size_t i = 0; i < e->as.call.arg_count; i++) {
        CallArg *arg = &e->as.call.args[i];
        if (arg->name.len > 0 && !has_named) {
            diag_error(ctx->diags, 24, arg->span, ctx->source_text, "argumen bernama tidak valid");
        }
        Type *exp = (i < n) ? sym->param_types[i] : NULL;
        Type *act = sema_check_expr(ctx, arg->value, exp);
        if (exp && !sema_type_assignable(exp, act)) {
            StrBuf b1, b2;
            strbuf_init(&b1); strbuf_init(&b2);
            diag_error(ctx->diags, 21, arg->span, ctx->source_text,
                       "tipe argumen tidak cocok: mengharapkan '%s', ditemukan '%s'",
                       type_debug_name(exp, &b1), type_debug_name(act, &b2));
            strbuf_destroy(&b1); strbuf_destroy(&b2);
        }
    }
    return sym->type;
}

Type *sema_check_expr(SemaCtx *ctx, Expr *e, Type *expected) {
    if (!e) return ctx->res->ty_error;
    Type *t = ctx->res->ty_error;

    switch (e->kind) {
        case EXPR_INT:
            t = (expected && type_is_int(expected)) ? expected : ctx->res->ty_i64;
            sema_check_int_range(ctx, e->as.int_lit.raw, false, t, e->span, NULL);
            break;
        case EXPR_FLOAT: {
            t = (expected && type_is_float(expected)) ? expected : ctx->res->ty_f64;
            double dummy = 0.0;
            if (!sema_parse_f64_literal(e->as.float_lit.raw, &dummy)) {
                diag_error(ctx->diags, 5, e->span, ctx->source_text, "literal float tidak valid");
            }
            break;
        }
        case EXPR_STRING:
            t = ctx->res->ty_str;
            break;
        case EXPR_INTERP:
            for (size_t i = 0; i < e->as.interp.part_count; i++) {
                InterpPart *pt = &e->as.interp.parts[i];
                if (!pt->is_expr) continue;
                Type *et = sema_check_expr(ctx, pt->expr, NULL);
                if (et->kind != TY_ERROR && et->kind != TY_STR &&
                    et->kind != TY_BOOL && !type_is_int(et)) {
                    diag_error(ctx->diags, 51, pt->expr->span, ctx->source_text,
                               "interpolasi string v0.2 mendukung str, bool, dan integer");
                }
            }
            t = ctx->res->ty_str;
            break;
        case EXPR_CHAR:
            t = (expected && type_is_int(expected)) ? expected : ctx->res->ty_u32;
            if (!int_fits_type((uint64_t)e->as.char_lit.codepoint, false, t)) {
                diag_error(ctx->diags, 28, e->span, ctx->source_text,
                           "nilai karakter di luar rentang tipe '%s'", type_debug_name(t, NULL));
            }
            break;
        case EXPR_BOOL:
            t = ctx->res->ty_bool;
            break;
        case EXPR_NULL:
            t = ctx->res->ty_null;
            break;
        case EXPR_AWAIT: {
            Type *inner = sema_check_expr(ctx, e->as.unary.operand, NULL);
            e->resolved_type = inner;
            return inner;
        }
        case EXPR_TRY: {
            Type *inner = sema_check_expr(ctx, e->as.unary.operand, NULL);
            if (!inner || inner->kind == TY_ERROR) {
                t = ctx->res->ty_error;
                break;
            }
            if (inner->kind != TY_ENUM || (inner->enum_builtin != 1u && inner->enum_builtin != 2u)) {
                diag_error(ctx->diags, 29, e->span, ctx->source_text,
                           "operator '?' hanya valid untuk Option<T> atau Result<T, E>");
                t = ctx->res->ty_error;
                break;
            }
            Type *ret = ctx->cur_ret_type;
            if (!ret || ret->kind != TY_ENUM || ret->enum_builtin != inner->enum_builtin) {
                diag_error(ctx->diags, 22, e->span, ctx->source_text,
                           "operator '?' mengharuskan fungsi saat ini mengembalikan %s yang kompatibel",
                           inner->enum_builtin == 1u ? "Option<...>" : "Result<..., E>");
                t = ctx->res->ty_error;
                break;
            }
            if (inner->enum_builtin == 2u && !sema_type_assignable(ret->type_arg1, inner->type_arg1)) {
                diag_error(ctx->diags, 22, e->span, ctx->source_text,
                           "tipe error pada operator '?' tidak cocok dengan tipe return Result<..., E>");
                t = ctx->res->ty_error;
                break;
            }
            t = inner->type_arg0;
            break;
        }
        case EXPR_OR_ELSE: {
            Type *inner = sema_check_expr(ctx, e->as.or_else.expr, NULL);
            if (!inner || inner->kind == TY_ERROR) {
                t = ctx->res->ty_error;
                break;
            }
            if (inner->kind != TY_ENUM || (inner->enum_builtin != 1u && inner->enum_builtin != 2u)) {
                diag_error(ctx->diags, 29, e->span, ctx->source_text,
                           "ekspresi 'or { ... }' hanya valid untuk Option<T> atau Result<T, E>");
                t = ctx->res->ty_error;
                break;
            }
            if (!sema_check_or_block(ctx, e->as.or_else.fallback, inner->type_arg0, e->span)) {
                t = ctx->res->ty_error;
                break;
            }
            t = inner->type_arg0;
            break;
        }
        case EXPR_SIZEOF:
            e->as.sizeof_expr.resolved_target = sema_resolve_typeref(ctx, e->as.sizeof_expr.target);
            if (e->as.sizeof_expr.resolved_target) sema_ensure_type_layout(ctx, e->as.sizeof_expr.resolved_target);
            t = ctx->res->ty_usize;
            break;
        case EXPR_STRUCT_LIT: {
            bool is_str_lit = str_eq_cstr(e->as.struct_lit.type_name, "str");
            int32_t sym_id = is_str_lit ? -1 : sema_scope_lookup_local(ctx->global, e->as.struct_lit.type_name);
            if (!is_str_lit &&
                (sym_id < 0 || ctx->res->symbols[sym_id].kind != SYM_TYPE ||
                 ctx->res->symbols[sym_id].type->kind != TY_STRUCT)) {
                diag_error(ctx->diags, 27, e->span, ctx->source_text,
                           "struct '%.*s' tidak ditemukan",
                           (int)e->as.struct_lit.type_name.len, e->as.struct_lit.type_name.data);
                t = ctx->res->ty_error;
                break;
            }
            Type *st = is_str_lit ? ctx->res->ty_str : ctx->res->symbols[sym_id].type;
            e->sym_id = sym_id;
            for (size_t i = 0; i < e->as.struct_lit.item_count; i++) {
                StructInitItem *it = &e->as.struct_lit.items[i];
                for (size_t j = 0; j < i; j++) {
                    if (str_eq(e->as.struct_lit.items[j].name, it->name)) {
                        diag_error(ctx->diags, 22, it->span, ctx->source_text,
                                   "field '%.*s' diinisialisasi lebih dari sekali",
                                   (int)it->name.len, it->name.data);
                        break;
                    }
                }
                Type *ft = NULL;
                if (is_str_lit) {
                    if (str_eq_cstr(it->name, "ptr")) ft = ctx->res->ty_ptr;
                    else if (str_eq_cstr(it->name, "len")) ft = ctx->res->ty_usize;
                } else {
                    for (uint32_t f = 0; f < st->field_count; f++) {
                        if (str_eq(st->fields[f].name, it->name)) { ft = st->fields[f].type; break; }
                    }
                }
                if (!ft) {
                    diag_error(ctx->diags, 32, it->span, ctx->source_text,
                               "field '%.*s' tidak ditemukan pada struct '%.*s'",
                               (int)it->name.len, it->name.data,
                               (int)e->as.struct_lit.type_name.len, e->as.struct_lit.type_name.data);
                    sema_check_expr(ctx, it->value, NULL);
                    continue;
                }
                Type *vt = sema_check_expr(ctx, it->value, ft);
                if (!sema_type_assignable(ft, vt)) {
                    StrBuf b1, b2;
                    strbuf_init(&b1); strbuf_init(&b2);
                    diag_error(ctx->diags, 21, it->value->span, ctx->source_text,
                               "tipe field '%.*s' tidak cocok: mengharapkan '%s', ditemukan '%s'",
                               (int)it->name.len, it->name.data,
                               type_debug_name(ft, &b1), type_debug_name(vt, &b2));
                    strbuf_destroy(&b1); strbuf_destroy(&b2);
                }
            }
            t = st;
            break;
        }
        case EXPR_IDENT: {
            if (str_eq_cstr(e->as.ident.name, "None")) {
                if (!expected || expected->kind != TY_ENUM || expected->enum_builtin != 1u) {
                    diag_error(ctx->diags, 21, e->span, ctx->source_text,
                               "'None' membutuhkan konteks tipe Option<T> atau ?T");
                    t = ctx->res->ty_error;
                } else {
                    e->variant_index = 0;
                    t = expected;
                }
                break;
            }
            int32_t sym_id = sema_scope_lookup(ctx, e->as.ident.name);
            if (sym_id < 0) {
                diag_error(ctx->diags, 20, e->span, ctx->source_text,
                           "simbol '%.*s' tidak dideklarasikan",
                           (int)e->as.ident.name.len, e->as.ident.name.data);
                t = ctx->res->ty_error;
            } else {
                Symbol *sym = &ctx->res->symbols[sym_id];
                if (sym->kind == SYM_FN || sym->kind == SYM_EXTERN_FN) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text,
                               "fungsi '%.*s' harus dipanggil dengan '()'",
                               (int)sym->name.len, sym->name.data);
                    t = ctx->res->ty_error;
                } else if (sym->kind == SYM_TYPE) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text,
                               "tipe '%.*s' tidak dapat digunakan sebagai nilai",
                               (int)sym->name.len, sym->name.data);
                    t = ctx->res->ty_error;
                } else {
                    sym->is_used = true;
                    e->sym_id = sym_id;
                    t = sym->type;
                }
            }
            break;
        }
        case EXPR_UNARY: {
            TokenKind op = e->as.unary.op;
            if (op == TOK_MINUS) {
                if (e->as.unary.operand && e->as.unary.operand->kind == EXPR_INT) {
                    t = (expected && type_is_int(expected)) ? expected : ctx->res->ty_i64;
                    sema_check_int_range(ctx, e->as.unary.operand->as.int_lit.raw, true, t, e->span, NULL);
                    e->as.unary.operand->resolved_type = t;
                } else if (e->as.unary.operand && e->as.unary.operand->kind == EXPR_FLOAT) {
                    t = (expected && type_is_float(expected)) ? expected : ctx->res->ty_f64;
                    e->as.unary.operand->resolved_type = t;
                } else {
                    Type *op_t = sema_check_expr(ctx, e->as.unary.operand, expected);
                    if (op_t->kind == TY_ERROR) t = ctx->res->ty_error;
                    else if (type_is_float(op_t) || (type_is_int(op_t) && op_t->is_signed)) t = op_t;
                    else {
                        diag_error(ctx->diags, 29, e->span, ctx->source_text,
                                   "operator '-' unary hanya valid untuk integer bertanda atau float");
                        t = ctx->res->ty_error;
                    }
                }
            } else if (op == TOK_BANG) {
                Type *op_t = sema_check_expr(ctx, e->as.unary.operand, ctx->res->ty_bool);
                if (op_t->kind != TY_ERROR && op_t->kind != TY_BOOL) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text, "operator '!' hanya valid untuk 'bool'");
                    t = ctx->res->ty_error;
                } else t = ctx->res->ty_bool;
            } else if (op == TOK_TILDE) {
                Type *op_t = sema_check_expr(ctx, e->as.unary.operand, expected);
                if (op_t->kind != TY_ERROR && !type_is_int(op_t)) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text, "operator '~' hanya valid untuk integer");
                    t = ctx->res->ty_error;
                } else t = op_t;
            } else if (op == TOK_AMP) {
                Type *op_t = sema_check_expr(ctx, e->as.unary.operand, NULL);
                bool dummy_mut = false;
                if (op_t->kind == TY_ERROR) t = ctx->res->ty_error;
                else if (!sema_is_lvalue(ctx, e->as.unary.operand, &dummy_mut)) {
                    diag_error(ctx->diags, 31, e->span, ctx->source_text, "operator '&' membutuhkan lvalue");
                    t = ctx->res->ty_error;
                } else t = sema_make_ptr_type(ctx, op_t);
            } else if (op == TOK_STAR) {
                Type *op_t = sema_check_expr(ctx, e->as.unary.operand, NULL);
                if (op_t->kind == TY_ERROR) t = ctx->res->ty_error;
                else if (op_t->kind != TY_TYPED_PTR) {
                    diag_error(ctx->diags, 31, e->span, ctx->source_text, "hanya pointer bertipe '*T' yang dapat di-dereferensi");
                    t = ctx->res->ty_error;
                } else t = op_t->elem;
            }
            break;
        }
        case EXPR_BINARY: {
            TokenKind op = e->as.binary.op;
            if (op == TOK_AMP_AMP || op == TOK_PIPE_PIPE) {
                Type *lt = sema_check_expr(ctx, e->as.binary.lhs, ctx->res->ty_bool);
                Type *rt = sema_check_expr(ctx, e->as.binary.rhs, ctx->res->ty_bool);
                if ((lt->kind != TY_ERROR && lt->kind != TY_BOOL) ||
                    (rt->kind != TY_ERROR && rt->kind != TY_BOOL)) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text, "operator '&&'/'||' membutuhkan 'bool'");
                    t = ctx->res->ty_error;
                } else t = ctx->res->ty_bool;
                break;
            }

            bool lhs_lit = is_untyped_int_expr(e->as.binary.lhs) || is_untyped_float_expr(e->as.binary.lhs);
            bool rhs_lit = is_untyped_int_expr(e->as.binary.rhs) || is_untyped_float_expr(e->as.binary.rhs);

            if (op == TOK_EQ_EQ || op == TOK_BANG_EQ) {
                Type *lt = NULL, *rt = NULL;
                if (lhs_lit && !rhs_lit) {
                    rt = sema_check_expr(ctx, e->as.binary.rhs, NULL);
                    lt = sema_check_expr(ctx, e->as.binary.lhs, (type_is_int(rt) || type_is_float(rt)) ? rt : NULL);
                } else {
                    lt = sema_check_expr(ctx, e->as.binary.lhs, NULL);
                    rt = sema_check_expr(ctx, e->as.binary.rhs, lt->kind == TY_NULL ? NULL : lt);
                }
                if (!sema_types_comparable_eq(lt, rt)) {
                    StrBuf b1, b2;
                    strbuf_init(&b1); strbuf_init(&b2);
                    diag_error(ctx->diags, 21, e->span, ctx->source_text,
                               "tidak dapat membandingkan '%s' dengan '%s'",
                               type_debug_name(lt, &b1), type_debug_name(rt, &b2));
                    strbuf_destroy(&b1); strbuf_destroy(&b2);
                    t = ctx->res->ty_error;
                } else t = ctx->res->ty_bool;
                break;
            }

            if (op == TOK_LT || op == TOK_LT_EQ || op == TOK_GT || op == TOK_GT_EQ) {
                Type *lt = NULL, *rt = NULL;
                if (lhs_lit && !rhs_lit) {
                    rt = sema_check_expr(ctx, e->as.binary.rhs, NULL);
                    lt = sema_check_expr(ctx, e->as.binary.lhs, (type_is_int(rt) || type_is_float(rt)) ? rt : NULL);
                } else {
                    lt = sema_check_expr(ctx, e->as.binary.lhs, NULL);
                    rt = sema_check_expr(ctx, e->as.binary.rhs, (type_is_int(lt) || type_is_float(lt)) ? lt : NULL);
                }
                if (lt->kind != TY_ERROR && rt->kind != TY_ERROR &&
                    ((!type_is_int(lt) && !type_is_float(lt)) || !type_eq(lt, rt))) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text,
                               "operator perbandingan urutan membutuhkan dua angka bertipe sama");
                    t = ctx->res->ty_error;
                    break;
                }
                t = ctx->res->ty_bool;
                break;
            }

            Type *hint = (expected && (type_is_int(expected) || type_is_float(expected))) ? expected : NULL;
            Type *lt = NULL, *rt = NULL;
            if (!hint && lhs_lit && !rhs_lit) {
                rt = sema_check_expr(ctx, e->as.binary.rhs, NULL);
                lt = sema_check_expr(ctx, e->as.binary.lhs, (type_is_int(rt) || type_is_float(rt)) ? rt : NULL);
            } else {
                lt = sema_check_expr(ctx, e->as.binary.lhs, hint);
                rt = sema_check_expr(ctx, e->as.binary.rhs, (type_is_int(lt) || type_is_float(lt)) ? lt : hint);
            }
            if (lt->kind == TY_ERROR || rt->kind == TY_ERROR) t = ctx->res->ty_error;
            else if (type_is_float(lt) && type_is_float(rt)) {
                if (op != TOK_PLUS && op != TOK_MINUS && op != TOK_STAR && op != TOK_SLASH) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text, "operator ini tidak valid untuk float");
                    t = ctx->res->ty_error;
                } else if (!type_eq(lt, rt)) {
                    diag_error(ctx->diags, 21, e->span, ctx->source_text, "tipe operand float tidak cocok");
                    t = ctx->res->ty_error;
                } else t = lt;
            } else if (!type_is_int(lt) || !type_is_int(rt)) {
                diag_error(ctx->diags, 29, e->span, ctx->source_text, "operator aritmatika/bitwise hanya valid untuk angka");
                t = ctx->res->ty_error;
            } else if (!type_eq(lt, rt)) {
                StrBuf b1, b2;
                strbuf_init(&b1); strbuf_init(&b2);
                diag_error(ctx->diags, 21, e->span, ctx->source_text,
                           "tipe operand tidak cocok: '%s' dan '%s'",
                           type_debug_name(lt, &b1), type_debug_name(rt, &b2));
                strbuf_destroy(&b1); strbuf_destroy(&b2);
                t = ctx->res->ty_error;
            } else t = lt;
            break;
        }
        case EXPR_CAST: {
            Type *dst = sema_resolve_typeref(ctx, e->as.cast.target);
            Type *src_hint = NULL;
            if (e->as.cast.expr && e->as.cast.expr->kind == EXPR_INT && type_is_int(dst)) {
                uint64_t mag = 0;
                if (sema_parse_u64_literal(e->as.cast.expr->as.int_lit.raw, &mag) && mag > (uint64_t)INT64_MAX) {
                    src_hint = ctx->res->ty_u64;
                }
            }
            Type *src = sema_check_expr(ctx, e->as.cast.expr, src_hint);
            if (!cast_allowed(src, dst)) {
                StrBuf b1, b2;
                strbuf_init(&b1); strbuf_init(&b2);
                diag_error(ctx->diags, 30, e->span, ctx->source_text,
                           "konversi 'as' dari '%s' ke '%s' tidak diizinkan",
                           type_debug_name(src, &b1), type_debug_name(dst, &b2));
                strbuf_destroy(&b1); strbuf_destroy(&b2);
                t = ctx->res->ty_error;
            } else t = dst;
            break;
        }
        case EXPR_CALL:
            t = check_call(ctx, e, expected);
            break;
        case EXPR_ARRAY_LIT: {
            Type *exp_elem = (expected && expected->kind == TY_ARRAY) ? expected->elem : NULL;
            if (e->as.array_lit.elem_count == 0) { t = ctx->res->ty_error; break; }
            Type *elem_t = sema_check_expr(ctx, e->as.array_lit.elems[0], exp_elem);
            if (exp_elem && elem_t->kind != TY_ERROR && !sema_type_assignable(exp_elem, elem_t)) {
                diag_error(ctx->diags, 21, e->as.array_lit.elems[0]->span, ctx->source_text,
                           "tipe elemen array literal tidak cocok");
            }
            Type *use_elem = exp_elem ? exp_elem : elem_t;
            uint32_t total_len = e->as.array_lit.is_repeat ? e->as.array_lit.repeat_count : (uint32_t)e->as.array_lit.elem_count;
            if (e->as.array_lit.is_repeat && (total_len == 0 || total_len > 65536u)) {
                diag_error(ctx->diags, 21, e->span, ctx->source_text,
                           "jumlah elemen array harus di antara 1..65536");
                t = ctx->res->ty_error;
                break;
            }
            for (size_t i = 1; i < e->as.array_lit.elem_count; i++) {
                Type *et = sema_check_expr(ctx, e->as.array_lit.elems[i], use_elem);
                if (use_elem->kind != TY_ERROR && et->kind != TY_ERROR && !sema_type_assignable(use_elem, et)) {
                    diag_error(ctx->diags, 21, e->as.array_lit.elems[i]->span, ctx->source_text,
                               "tipe elemen array literal tidak seragam");
                }
            }
            t = (use_elem->kind == TY_ERROR) ? ctx->res->ty_error : sema_make_array_type(ctx, use_elem, total_len);
            break;
        }
        case EXPR_INDEX: {
            Type *obj_t = sema_check_expr(ctx, e->as.index.object, NULL);
            Type *idx_t = sema_check_expr(ctx, e->as.index.index, ctx->res->ty_usize);
            if (obj_t->kind == TY_ERROR) t = ctx->res->ty_error;
            else if (obj_t->kind != TY_ARRAY && obj_t->kind != TY_SLICE && obj_t->kind != TY_TYPED_PTR) {
                diag_error(ctx->diags, 29, e->span, ctx->source_text, "operator '[]' hanya valid pada array/slice/pointer");
                t = ctx->res->ty_error;
            } else {
                if (idx_t->kind != TY_ERROR && !type_is_int(idx_t)) {
                    diag_error(ctx->diags, 21, e->as.index.index->span, ctx->source_text,
                               "indeks array/slice/pointer harus integer");
                }
                t = obj_t->elem;
            }
            break;
        }
        case EXPR_FIELD: {
            /* Check EnumName.UnitVariant first before treating left side as a value */
            if (e->as.field.object && e->as.field.object->kind == EXPR_IDENT) {
                int32_t tsym = sema_scope_lookup_local(ctx->global, e->as.field.object->as.ident.name);
                if (tsym >= 0 && ctx->res->symbols[tsym].kind == SYM_TYPE &&
                    ctx->res->symbols[tsym].type->kind == TY_ENUM) {
                    Type *et = ctx->res->symbols[tsym].type;
                    int32_t vidx = sema_find_enum_variant(et, e->as.field.field);
                    if (vidx < 0) {
                        diag_error(ctx->diags, 20, e->span, ctx->source_text,
                                   "varian '%.*s' tidak ditemukan pada enum '%.*s'",
                                   (int)e->as.field.field.len, e->as.field.field.data,
                                   (int)et->name.len, et->name.data);
                        t = ctx->res->ty_error;
                    } else if (et->variants[vidx].payload_count != 0) {
                        diag_error(ctx->diags, 24, e->span, ctx->source_text,
                                   "varian '%.*s' membutuhkan %u payload argumen",
                                   (int)e->as.field.field.len, e->as.field.field.data,
                                   et->variants[vidx].payload_count);
                        t = ctx->res->ty_error;
                    } else {
                        e->as.field.is_enum_unit = true;
                        e->variant_index = vidx;
                        t = et;
                    }
                    break;
                }
            }
            /* Check Window.widget_id.value / Window.widget_id.text (runtime read) */
            if (ctx->ui_doc && e->as.field.object && e->as.field.object->kind == EXPR_FIELD &&
                e->as.field.object->as.field.object &&
                e->as.field.object->as.field.object->kind == EXPR_IDENT &&
                (str_eq_cstr(e->as.field.field, "value") || str_eq_cstr(e->as.field.field, "text"))) {
                StrView win_name = e->as.field.object->as.field.object->as.ident.name;
                StrView wid_name = e->as.field.object->as.field.field;
                const CziNode *wn = czi_find_widget(ctx->ui_doc, win_name, wid_name);
                if (wn) {
                    if (str_eq_cstr(e->as.field.field, "text")) {
                        e->as.field.is_ui_text = true;
                        e->as.field.ui_widget_id = wn->widget_id;
                        t = ctx->res->ty_str;
                    } else {
                        e->as.field.is_ui_value = true;
                        e->as.field.ui_widget_id = wn->widget_id;
                        t = ctx->res->ty_i64;
                    }
                    break;
                }
            }
            Type *obj_t = sema_check_expr(ctx, e->as.field.object, NULL);
            if (obj_t->kind == TY_ERROR) t = ctx->res->ty_error;
            else if (obj_t->kind == TY_STR) {
                if (str_eq_cstr(e->as.field.field, "ptr"))      t = sema_make_ptr_type(ctx, ctx->res->ty_u8);
                else if (str_eq_cstr(e->as.field.field, "len")) t = ctx->res->ty_usize;
                else {
                    diag_error(ctx->diags, 32, e->span, ctx->source_text,
                               "field '%.*s' tidak ditemukan pada 'str'",
                               (int)e->as.field.field.len, e->as.field.field.data);
                    t = ctx->res->ty_error;
                }
            } else if (obj_t->kind == TY_SLICE || obj_t->kind == TY_ARRAY) {
                if (str_eq_cstr(e->as.field.field, "ptr"))      t = sema_make_ptr_type(ctx, obj_t->elem);
                else if (str_eq_cstr(e->as.field.field, "len")) t = ctx->res->ty_usize;
                else {
                    diag_error(ctx->diags, 32, e->span, ctx->source_text,
                               "field '%.*s' tidak ditemukan pada array/slice",
                               (int)e->as.field.field.len, e->as.field.field.data);
                    t = ctx->res->ty_error;
                }
            } else if (obj_t->kind == TY_STRUCT ||
                       (obj_t->kind == TY_TYPED_PTR && obj_t->elem && obj_t->elem->kind == TY_STRUCT)) {
                const Type *st = (obj_t->kind == TY_TYPED_PTR) ? obj_t->elem : obj_t;
                const StructField *found = NULL;
                for (uint32_t f = 0; f < st->field_count; f++) {
                    if (str_eq(st->fields[f].name, e->as.field.field)) { found = &st->fields[f]; break; }
                }
                if (!found) {
                    diag_error(ctx->diags, 32, e->span, ctx->source_text,
                               "field '%.*s' tidak ditemukan pada struct '%.*s'",
                               (int)e->as.field.field.len, e->as.field.field.data,
                               (int)st->name.len, st->name.data);
                    t = ctx->res->ty_error;
                } else {
                    e->as.field.field_offset = found->offset;
                    t = found->type;
                }
            } else {
                diag_error(ctx->diags, 32, e->span, ctx->source_text,
                           "akses field tidak didukung pada tipe '%s'", type_debug_name(obj_t, NULL));
                t = ctx->res->ty_error;
            }
            break;
        }
    }

    e->resolved_type = t;
    return t;
}

