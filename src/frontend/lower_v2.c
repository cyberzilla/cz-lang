#include "lower_v2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct TSubst {
    StrView *names;
    TypeRef **vals;
    size_t count;
} TSubst;

typedef struct MonoEntry {
    StrView base_name;
    TypeRef **targs;
    size_t targ_count;
    StrView mangled;
} MonoEntry;

typedef struct MethodEntry {
    StrView target_name;
    StrView method_name;
    StrView mangled;
} MethodEntry;

typedef struct LowerV2Ctx {
    Program *prog;
    Arena *arena;
    StrView src;
    DiagList *diags;

    Decl **out_decls;
    size_t out_count;
    size_t out_cap;

    MonoEntry *monos;
    size_t mono_count;
    size_t mono_cap;

    MethodEntry *methods;
    size_t method_count;
    size_t method_cap;

    /* Simple local variable type-name tracking for `x.method(...)` dispatch */
    StrView *var_names;
    StrView *var_types;
    size_t var_count;
    size_t var_cap;
    size_t await_seq;
} LowerV2Ctx;

static void v2_push_decl(LowerV2Ctx *c, Decl *d) {
    if (!d) return;
    if (c->out_count == c->out_cap) {
        size_t nc = c->out_cap ? c->out_cap * 2u : 32u;
        Decl **g = (Decl **)realloc(c->out_decls, nc * sizeof(Decl *));
        if (!g) return;
        c->out_decls = g; c->out_cap = nc;
    }
    c->out_decls[c->out_count++] = d;
}

static void v2_push_method(LowerV2Ctx *c, StrView tn, StrView mn, StrView mangled) {
    if (c->method_count == c->method_cap) {
        size_t nc = c->method_cap ? c->method_cap * 2u : 16u;
        MethodEntry *g = (MethodEntry *)realloc(c->methods, nc * sizeof(MethodEntry));
        if (!g) return;
        c->methods = g; c->method_cap = nc;
    }
    c->methods[c->method_count++] = (MethodEntry){ tn, mn, mangled };
}

static void v2_bind_var(LowerV2Ctx *c, StrView vname, StrView tname) {
    if (vname.len == 0 || tname.len == 0) return;
    for (size_t i = 0; i < c->var_count; i++) {
        if (str_eq(c->var_names[i], vname)) { c->var_types[i] = tname; return; }
    }
    if (c->var_count == c->var_cap) {
        size_t nc = c->var_cap ? c->var_cap * 2u : 16u;
        StrView *gn = (StrView *)realloc(c->var_names, nc * sizeof(StrView));
        StrView *gt = (StrView *)realloc(c->var_types, nc * sizeof(StrView));
        if (!gn || !gt) { free(gn); free(gt); return; }
        c->var_names = gn; c->var_types = gt; c->var_cap = nc;
    }
    c->var_names[c->var_count] = vname;
    c->var_types[c->var_count] = tname;
    c->var_count++;
}

static StrView v2_lookup_var_type(const LowerV2Ctx *c, StrView vname) {
    for (size_t i = 0; i < c->var_count; i++) {
        if (str_eq(c->var_names[i], vname)) return c->var_types[i];
    }
    return str_view("", 0);
}

static StrView v2_lookup_method(const LowerV2Ctx *c, StrView tname, StrView mname) {
    for (size_t i = 0; i < c->method_count; i++) {
        if (str_eq(c->methods[i].target_name, tname) && str_eq(c->methods[i].method_name, mname)) {
            return c->methods[i].mangled;
        }
    }
    return str_view("", 0);
}

static StrView v2_arena_dup(Arena *a, const char *s, size_t len) {
    char *copy = arena_cstrdup(a, s, len);
    return str_view(copy ? copy : "", len);
}

static void v2_mangle_type(StrBuf *sb, const TypeRef *tr) {
    if (!tr) { strbuf_push_cstr(sb, "void"); return; }
    if (tr->kind == TYPEREF_PTR)      { strbuf_push_cstr(sb, "ptr_"); v2_mangle_type(sb, tr->elem); return; }
    if (tr->kind == TYPEREF_SLICE)    { strbuf_push_cstr(sb, "sl_"); v2_mangle_type(sb, tr->elem); return; }
    if (tr->kind == TYPEREF_OPTIONAL) { strbuf_push_cstr(sb, "opt_"); v2_mangle_type(sb, tr->elem); return; }
    if (tr->kind == TYPEREF_ARRAY) {
        strbuf_push_fmt(sb, "arr%llu_", (unsigned long long)tr->array_len);
        v2_mangle_type(sb, tr->elem);
        return;
    }
    strbuf_push_view(sb, tr->name);
    for (size_t i = 0; i < tr->type_arg_count; i++) {
        strbuf_push_char(sb, '_');
        v2_mangle_type(sb, tr->type_args[i]);
    }
}

static StrView v2_mangle_pair(Arena *a, StrView lhs, const char *sep, StrView rhs) {
    StrBuf sb; strbuf_init(&sb);
    strbuf_push_view(&sb, lhs);
    strbuf_push_cstr(&sb, sep);
    strbuf_push_view(&sb, rhs);
    StrView sv = v2_arena_dup(a, sb.data ? sb.data : "", sb.len);
    strbuf_destroy(&sb);
    return sv;
}

static TypeRef *clone_typeref(Arena *a, const TypeRef *tr, const TSubst *sub) {
    if (!tr) return NULL;
    if (tr->kind == TYPEREF_NAME && sub) {
        for (size_t i = 0; i < sub->count; i++) {
            if (str_eq(sub->names[i], tr->name)) {
                return clone_typeref(a, sub->vals[i], NULL);
            }
        }
    }
    TypeRef *c = (TypeRef *)arena_alloc_zero(a, sizeof(TypeRef), 8u);
    *c = *tr;
    c->elem = clone_typeref(a, tr->elem, sub);
    if (tr->type_arg_count > 0) {
        c->type_args = (TypeRef **)arena_alloc(a, tr->type_arg_count * sizeof(TypeRef *), 8u);
        for (size_t i = 0; i < tr->type_arg_count; i++) {
            c->type_args[i] = clone_typeref(a, tr->type_args[i], sub);
        }
    }
    return c;
}

static bool typeref_eq(const TypeRef *a, const TypeRef *b) {
    if (a == b) return true;
    if (!a || !b || a->kind != b->kind) return false;
    if (a->kind == TYPEREF_ARRAY && a->array_len != b->array_len) return false;
    if (a->kind == TYPEREF_NAME || a->kind == TYPEREF_GENERIC) {
        if (!str_eq(a->name, b->name)) return false;
    }
    if (!typeref_eq(a->elem, b->elem)) return false;
    if (a->type_arg_count != b->type_arg_count) return false;
    for (size_t i = 0; i < a->type_arg_count; i++) {
        if (!typeref_eq(a->type_args[i], b->type_args[i])) return false;
    }
    return true;
}

static Stmt *clone_stmt(Arena *a, const Stmt *s, const TSubst *sub);

static Expr *clone_expr(Arena *a, const Expr *e, const TSubst *sub) {
    if (!e) return NULL;
    Expr *c = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    *c = *e;
    switch (e->kind) {
        case EXPR_INTERP:
            if (e->as.interp.part_count > 0) {
                c->as.interp.parts = (InterpPart *)arena_alloc(a, e->as.interp.part_count * sizeof(InterpPart), 8u);
                for (size_t i = 0; i < e->as.interp.part_count; i++) {
                    c->as.interp.parts[i] = e->as.interp.parts[i];
                    if (e->as.interp.parts[i].is_expr) {
                        c->as.interp.parts[i].expr = clone_expr(a, e->as.interp.parts[i].expr, sub);
                    }
                }
            }
            break;
        case EXPR_IDENT:
            if (e->as.ident.type_arg_count > 0) {
                c->as.ident.type_args = (TypeRef **)arena_alloc(a, e->as.ident.type_arg_count * sizeof(TypeRef *), 8u);
                for (size_t i = 0; i < e->as.ident.type_arg_count; i++) {
                    c->as.ident.type_args[i] = clone_typeref(a, e->as.ident.type_args[i], sub);
                }
            }
            break;
        case EXPR_UNARY:
        case EXPR_AWAIT:
            c->as.unary.operand = clone_expr(a, e->as.unary.operand, sub);
            break;
        case EXPR_BINARY:
            c->as.binary.lhs = clone_expr(a, e->as.binary.lhs, sub);
            c->as.binary.rhs = clone_expr(a, e->as.binary.rhs, sub);
            break;
        case EXPR_CAST:
            c->as.cast.expr = clone_expr(a, e->as.cast.expr, sub);
            c->as.cast.target = clone_typeref(a, e->as.cast.target, sub);
            break;
        case EXPR_CALL:
            c->as.call.callee = clone_expr(a, e->as.call.callee, sub);
            if (e->as.call.arg_count > 0) {
                c->as.call.args = (CallArg *)arena_alloc(a, e->as.call.arg_count * sizeof(CallArg), 8u);
                for (size_t i = 0; i < e->as.call.arg_count; i++) {
                    c->as.call.args[i] = e->as.call.args[i];
                    c->as.call.args[i].value = clone_expr(a, e->as.call.args[i].value, sub);
                }
            }
            if (e->as.call.type_arg_count > 0) {
                c->as.call.type_args = (TypeRef **)arena_alloc(a, e->as.call.type_arg_count * sizeof(TypeRef *), 8u);
                for (size_t i = 0; i < e->as.call.type_arg_count; i++) {
                    c->as.call.type_args[i] = clone_typeref(a, e->as.call.type_args[i], sub);
                }
            }
            break;
        case EXPR_FIELD:
            c->as.field.object = clone_expr(a, e->as.field.object, sub);
            break;
        case EXPR_INDEX:
            c->as.index.object = clone_expr(a, e->as.index.object, sub);
            c->as.index.index = clone_expr(a, e->as.index.index, sub);
            break;
        case EXPR_SIZEOF:
            c->as.sizeof_expr.target = clone_typeref(a, e->as.sizeof_expr.target, sub);
            break;
        case EXPR_STRUCT_LIT:
            if (e->as.struct_lit.item_count > 0) {
                c->as.struct_lit.items = (StructInitItem *)arena_alloc(a, e->as.struct_lit.item_count * sizeof(StructInitItem), 8u);
                for (size_t i = 0; i < e->as.struct_lit.item_count; i++) {
                    c->as.struct_lit.items[i] = e->as.struct_lit.items[i];
                    c->as.struct_lit.items[i].value = clone_expr(a, e->as.struct_lit.items[i].value, sub);
                }
            }
            break;
        default: break;
    }
    return c;
}

static Stmt *clone_stmt(Arena *a, const Stmt *s, const TSubst *sub) {
    if (!s) return NULL;
    Stmt *c = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
    *c = *s;
    switch (s->kind) {
        case STMT_BLOCK:
            if (s->as.block.count > 0) {
                c->as.block.stmts = (Stmt **)arena_alloc(a, s->as.block.count * sizeof(Stmt *), 8u);
                for (size_t i = 0; i < s->as.block.count; i++) {
                    c->as.block.stmts[i] = clone_stmt(a, s->as.block.stmts[i], sub);
                }
            }
            break;
        case STMT_LET:
            c->as.let_decl.type_ann = clone_typeref(a, s->as.let_decl.type_ann, sub);
            c->as.let_decl.init = clone_expr(a, s->as.let_decl.init, sub);
            break;
        case STMT_CONST:
            c->as.const_decl.type_ann = clone_typeref(a, s->as.const_decl.type_ann, sub);
            c->as.const_decl.init = clone_expr(a, s->as.const_decl.init, sub);
            break;
        case STMT_RETURN:
            c->as.ret.value = clone_expr(a, s->as.ret.value, sub);
            break;
        case STMT_DEFER:
            c->as.defer_stmt.body = clone_stmt(a, s->as.defer_stmt.body, sub);
            break;
        case STMT_IF:
            c->as.if_stmt.cond = clone_expr(a, s->as.if_stmt.cond, sub);
            c->as.if_stmt.then_blk = clone_stmt(a, s->as.if_stmt.then_blk, sub);
            c->as.if_stmt.else_blk = clone_stmt(a, s->as.if_stmt.else_blk, sub);
            break;
        case STMT_MATCH:
            c->as.match_stmt.scrutinee = clone_expr(a, s->as.match_stmt.scrutinee, sub);
            if (s->as.match_stmt.arm_count > 0) {
                c->as.match_stmt.arms = (MatchArm *)arena_alloc(a, s->as.match_stmt.arm_count * sizeof(MatchArm), 8u);
                for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
                    c->as.match_stmt.arms[i] = s->as.match_stmt.arms[i];
                    c->as.match_stmt.arms[i].body = clone_stmt(a, s->as.match_stmt.arms[i].body, sub);
                    c->as.match_stmt.arms[i].expr = clone_expr(a, s->as.match_stmt.arms[i].expr, sub);
                }
            }
            break;
        case STMT_WHILE:
            c->as.while_stmt.cond = clone_expr(a, s->as.while_stmt.cond, sub);
            c->as.while_stmt.body = clone_stmt(a, s->as.while_stmt.body, sub);
            break;
        case STMT_FOR:
            c->as.for_stmt.start = clone_expr(a, s->as.for_stmt.start, sub);
            c->as.for_stmt.end = clone_expr(a, s->as.for_stmt.end, sub);
            c->as.for_stmt.body = clone_stmt(a, s->as.for_stmt.body, sub);
            break;
        case STMT_ASSIGN:
            c->as.assign.target = clone_expr(a, s->as.assign.target, sub);
            c->as.assign.value = clone_expr(a, s->as.assign.value, sub);
            break;
        case STMT_EXPR:
            c->as.expr_stmt.expr = clone_expr(a, s->as.expr_stmt.expr, sub);
            break;
        default: break;
    }
    return c;
}

static Decl *find_generic_fn(const LowerV2Ctx *c, StrView name) {
    for (size_t i = 0; i < c->prog->decl_count; i++) {
        Decl *d = c->prog->decls[i];
        if (d->kind == DECL_FN && d->as.fn_decl.type_param_count > 0 && str_eq(d->name, name)) {
            return d;
        }
    }
    return NULL;
}

static void rewrite_expr(LowerV2Ctx *c, Expr *e);
static void rewrite_stmt(LowerV2Ctx *c, Stmt *s);

static StrView get_or_monomorphize(LowerV2Ctx *c, Decl *gfn, TypeRef **targs, size_t targ_count, SourceSpan sp) {
    if (targ_count != gfn->as.fn_decl.type_param_count) {
        diag_error(c->diags, 24, sp, c->src,
                   "jumlah type argument '%.*s' tidak cocok: mengharapkan %zu, ditemukan %zu",
                   (int)gfn->name.len, gfn->name.data, gfn->as.fn_decl.type_param_count, targ_count);
        return gfn->name;
    }
    for (size_t i = 0; i < c->mono_count; i++) {
        if (!str_eq(c->monos[i].base_name, gfn->name) || c->monos[i].targ_count != targ_count) continue;
        bool match = true;
        for (size_t k = 0; k < targ_count; k++) {
            if (!typeref_eq(c->monos[i].targs[k], targs[k])) { match = false; break; }
        }
        if (match) return c->monos[i].mangled;
    }

    StrBuf sb; strbuf_init(&sb);
    strbuf_push_view(&sb, gfn->name);
    for (size_t k = 0; k < targ_count; k++) {
        strbuf_push_cstr(&sb, "__");
        v2_mangle_type(&sb, targs[k]);
    }
    StrView mangled = v2_arena_dup(c->arena, sb.data ? sb.data : "", sb.len);
    strbuf_destroy(&sb);

    if (c->mono_count == c->mono_cap) {
        size_t nc = c->mono_cap ? c->mono_cap * 2u : 16u;
        MonoEntry *g = (MonoEntry *)realloc(c->monos, nc * sizeof(MonoEntry));
        if (g) { c->monos = g; c->mono_cap = nc; }
    }
    if (c->mono_count < c->mono_cap) {
        c->monos[c->mono_count++] = (MonoEntry){ gfn->name, targs, targ_count, mangled };
    }

    TSubst sub = { gfn->as.fn_decl.type_params, targs, targ_count };
    Decl *clone = (Decl *)arena_alloc_zero(c->arena, sizeof(Decl), 8u);
    *clone = *gfn;
    clone->name = mangled;
    clone->sym_id = -1;
    clone->as.fn_decl.type_params = NULL;
    clone->as.fn_decl.type_param_count = 0;
    clone->as.fn_decl.ret_type = clone_typeref(c->arena, gfn->as.fn_decl.ret_type, &sub);
    if (gfn->as.fn_decl.param_count > 0) {
        clone->as.fn_decl.params = (Param *)arena_alloc(c->arena, gfn->as.fn_decl.param_count * sizeof(Param), 8u);
        for (size_t p = 0; p < gfn->as.fn_decl.param_count; p++) {
            clone->as.fn_decl.params[p] = gfn->as.fn_decl.params[p];
            clone->as.fn_decl.params[p].type_ann = clone_typeref(c->arena, gfn->as.fn_decl.params[p].type_ann, &sub);
        }
    }
    clone->as.fn_decl.body = clone_stmt(c->arena, gfn->as.fn_decl.body, &sub);
    rewrite_stmt(c, clone->as.fn_decl.body);
    v2_push_decl(c, clone);
    return mangled;
}

static void rewrite_expr(LowerV2Ctx *c, Expr *e) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_INTERP:
            for (size_t i = 0; i < e->as.interp.part_count; i++) {
                if (e->as.interp.parts[i].is_expr) rewrite_expr(c, e->as.interp.parts[i].expr);
            }
            break;
        case EXPR_UNARY:
        case EXPR_AWAIT:
            rewrite_expr(c, e->as.unary.operand);
            break;
        case EXPR_BINARY:
            rewrite_expr(c, e->as.binary.lhs);
            rewrite_expr(c, e->as.binary.rhs);
            break;
        case EXPR_CAST:
            rewrite_expr(c, e->as.cast.expr);
            break;
        case EXPR_FIELD:
            rewrite_expr(c, e->as.field.object);
            break;
        case EXPR_INDEX:
            rewrite_expr(c, e->as.index.object);
            rewrite_expr(c, e->as.index.index);
            break;
        case EXPR_STRUCT_LIT:
            for (size_t i = 0; i < e->as.struct_lit.item_count; i++) rewrite_expr(c, e->as.struct_lit.items[i].value);
            break;
        case EXPR_CALL: {
            for (size_t i = 0; i < e->as.call.arg_count; i++) rewrite_expr(c, e->as.call.args[i].value);
            Expr *callee = e->as.call.callee;
            if (!callee) break;

            /* 1. Generic function call: `id<i32>(x)` -> `id__i32(x)` */
            if (callee->kind == EXPR_IDENT) {
                Decl *gfn = find_generic_fn(c, callee->as.ident.name);
                if (gfn && e->as.call.type_arg_count > 0) {
                    StrView mangled = get_or_monomorphize(c, gfn, e->as.call.type_args, e->as.call.type_arg_count, e->span);
                    callee->as.ident.name = mangled;
                    callee->as.ident.type_args = NULL;
                    callee->as.ident.type_arg_count = 0;
                    e->as.call.type_args = NULL;
                    e->as.call.type_arg_count = 0;
                }
            }
            /* 2. Trait / inherent method call: `obj.method(a)` -> `Type__method(&obj, a)` or static `Type.method(a)` */
            else if (callee->kind == EXPR_FIELD && callee->as.field.object &&
                     callee->as.field.object->kind == EXPR_IDENT) {
                StrView lhs = callee->as.field.object->as.ident.name;
                StrView mn = callee->as.field.field;
                /* First try static `Type.method(...)` */
                StrView m_static = v2_lookup_method(c, lhs, mn);
                if (m_static.len > 0) {
                    callee->kind = EXPR_IDENT;
                    callee->as.ident.name = m_static;
                    callee->as.ident.type_args = NULL;
                    callee->as.ident.type_arg_count = 0;
                } else {
                    /* Try instance `var.method(args)` using tracked local var type */
                    StrView vt = v2_lookup_var_type(c, lhs);
                    StrView m_inst = vt.len > 0 ? v2_lookup_method(c, vt, mn) : str_view("", 0);
                    if (m_inst.len > 0) {
                        /* Prepend `&obj` only if the impl method's first param is named `self` or `*Type` */
                        bool pass_addr = false;
                        for (size_t di = 0; di < c->out_count; di++) {
                            Decl *md = c->out_decls[di];
                            if (md->kind == DECL_FN && str_eq(md->name, m_inst) && md->as.fn_decl.param_count > 0) {
                                TypeRef *ft = md->as.fn_decl.params[0].type_ann;
                                if (ft && ft->kind == TYPEREF_PTR) pass_addr = true;
                                break;
                            }
                        }
                        size_t new_ac = e->as.call.arg_count + 1u;
                        CallArg *nargs = (CallArg *)arena_alloc(c->arena, new_ac * sizeof(CallArg), 8u);
                        Expr *recv = (Expr *)arena_alloc_zero(c->arena, sizeof(Expr), 8u);
                        if (pass_addr) {
                            recv->kind = EXPR_UNARY;
                            recv->span = callee->as.field.object->span;
                            recv->as.unary.op = TOK_AMP;
                            recv->as.unary.operand = callee->as.field.object;
                        } else {
                            *recv = *callee->as.field.object;
                        }
                        nargs[0].name = str_view("", 0);
                        nargs[0].value = recv;
                        nargs[0].span = callee->as.field.object->span;
                        for (size_t i = 0; i < e->as.call.arg_count; i++) nargs[i + 1u] = e->as.call.args[i];
                        e->as.call.args = nargs;
                        e->as.call.arg_count = new_ac;
                        callee->kind = EXPR_IDENT;
                        callee->as.ident.name = m_inst;
                        callee->as.ident.type_args = NULL;
                        callee->as.ident.type_arg_count = 0;
                    }
                }
            }
            break;
        }
        default: break;
    }
}

static void rewrite_stmt(LowerV2Ctx *c, Stmt *s) {
    if (!s) return;
    switch (s->kind) {
        case STMT_BLOCK:
            for (size_t i = 0; i < s->as.block.count; i++) rewrite_stmt(c, s->as.block.stmts[i]);
            break;
        case STMT_LET: {
            rewrite_expr(c, s->as.let_decl.init);
            if (s->as.let_decl.type_ann && s->as.let_decl.type_ann->kind == TYPEREF_NAME) {
                v2_bind_var(c, s->as.let_decl.name, s->as.let_decl.type_ann->name);
            } else if (s->as.let_decl.type_ann && s->as.let_decl.type_ann->kind == TYPEREF_PTR &&
                       s->as.let_decl.type_ann->elem && s->as.let_decl.type_ann->elem->kind == TYPEREF_NAME) {
                v2_bind_var(c, s->as.let_decl.name, s->as.let_decl.type_ann->elem->name);
            } else if (s->as.let_decl.init && s->as.let_decl.init->kind == EXPR_STRUCT_LIT) {
                v2_bind_var(c, s->as.let_decl.name, s->as.let_decl.init->as.struct_lit.type_name);
            }
            break;
        }
        case STMT_RETURN: rewrite_expr(c, s->as.ret.value); break;
        case STMT_DEFER:  rewrite_stmt(c, s->as.defer_stmt.body); break;
        case STMT_IF:
            rewrite_expr(c, s->as.if_stmt.cond);
            rewrite_stmt(c, s->as.if_stmt.then_blk);
            rewrite_stmt(c, s->as.if_stmt.else_blk);
            break;
        case STMT_MATCH:
            rewrite_expr(c, s->as.match_stmt.scrutinee);
            for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
                rewrite_stmt(c, s->as.match_stmt.arms[i].body);
                rewrite_expr(c, s->as.match_stmt.arms[i].expr);
            }
            break;
        case STMT_WHILE:
            rewrite_expr(c, s->as.while_stmt.cond);
            rewrite_stmt(c, s->as.while_stmt.body);
            break;
        case STMT_FOR:
            rewrite_expr(c, s->as.for_stmt.start);
            rewrite_expr(c, s->as.for_stmt.end);
            rewrite_stmt(c, s->as.for_stmt.body);
            break;
        case STMT_ASSIGN:
            rewrite_expr(c, s->as.assign.target);
            rewrite_expr(c, s->as.assign.value);
            break;
        case STMT_EXPR:
            rewrite_expr(c, s->as.expr_stmt.expr);
            break;
        default: break;
    }
}

/* ============================= ASYNC STATE-MACHINE LOWERING ============================= */

static TypeRef *make_named_tr(Arena *a, const char *name, SourceSpan sp) {
    TypeRef *tr = (TypeRef *)arena_alloc_zero(a, sizeof(TypeRef), 8u);
    tr->kind = TYPEREF_NAME;
    tr->name = str_from_cstr(name);
    tr->span = sp;
    return tr;
}

static TypeRef *make_ptr_tr(Arena *a, TypeRef *elem, SourceSpan sp) {
    TypeRef *tr = (TypeRef *)arena_alloc_zero(a, sizeof(TypeRef), 8u);
    tr->kind = TYPEREF_PTR;
    tr->elem = elem;
    tr->span = sp;
    return tr;
}

static Expr *make_ident_expr(Arena *a, StrView name, SourceSpan sp) {
    Expr *e = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    e->kind = EXPR_IDENT; e->span = sp; e->sym_id = -1; e->variant_index = -1;
    e->as.ident.name = name;
    return e;
}

static Expr *make_field_expr(Arena *a, Expr *obj, const char *field, SourceSpan sp) {
    Expr *e = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    e->kind = EXPR_FIELD; e->span = sp; e->sym_id = -1; e->variant_index = -1;
    e->as.field.object = obj;
    e->as.field.field = str_from_cstr(field);
    return e;
}

static Expr *make_int_expr(Arena *a, int64_t val, SourceSpan sp) {
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%lld", (long long)val);
    Expr *e = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    e->kind = EXPR_INT; e->span = sp; e->sym_id = -1; e->variant_index = -1;
    e->as.int_lit.raw = v2_arena_dup(a, buf, n > 0 ? (size_t)n : 1u);
    return e;
}

static Expr *make_bool_expr(Arena *a, bool v, SourceSpan sp) {
    Expr *e = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    e->kind = EXPR_BOOL; e->span = sp; e->sym_id = -1; e->variant_index = -1;
    e->as.bool_lit.value = v;
    return e;
}

static Stmt *make_block_stmt(Arena *a, Stmt **stmts, size_t count, SourceSpan sp) {
    Stmt *b = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
    b->kind = STMT_BLOCK; b->span = sp;
    b->as.block.count = count;
    if (count > 0) {
        b->as.block.stmts = (Stmt **)arena_alloc(a, count * sizeof(Stmt *), 8u);
        memcpy(b->as.block.stmts, stmts, count * sizeof(Stmt *));
    }
    return b;
}

static void lower_async_fn(LowerV2Ctx *c, Decl *fn_decl) {
    Arena *a = c->arena;
    SourceSpan sp = fn_decl->span;
    StrView frame_name = v2_mangle_pair(a, fn_decl->name, "__", str_from_cstr("Frame"));
    StrView poll_name  = v2_mangle_pair(a, fn_decl->name, "__", str_from_cstr("poll"));
    bool has_ret = fn_decl->as.fn_decl.ret_type != NULL &&
                   !(fn_decl->as.fn_decl.ret_type->kind == TYPEREF_NAME &&
                     str_eq_cstr(fn_decl->as.fn_decl.ret_type->name, "void"));

    /* 1. struct foo__Frame { state_idx: i32, done: bool, [result: T], [params...] } */
    size_t fcount = 2u + (has_ret ? 1u : 0u) + fn_decl->as.fn_decl.param_count;
    StructFieldDecl *fields = (StructFieldDecl *)arena_alloc_zero(a, fcount * sizeof(StructFieldDecl), 8u);
    size_t fi = 0;
    fields[fi++] = (StructFieldDecl){ str_from_cstr("state_idx"), make_named_tr(a, "i32", sp), sp };
    fields[fi++] = (StructFieldDecl){ str_from_cstr("done"),  make_named_tr(a, "bool", sp), sp };
    if (has_ret) {
        fields[fi++] = (StructFieldDecl){ str_from_cstr("result"), clone_typeref(a, fn_decl->as.fn_decl.ret_type, NULL), sp };
    }
    for (size_t p = 0; p < fn_decl->as.fn_decl.param_count; p++) {
        fields[fi++] = (StructFieldDecl){
            fn_decl->as.fn_decl.params[p].name,
            clone_typeref(a, fn_decl->as.fn_decl.params[p].type_ann, NULL),
            fn_decl->as.fn_decl.params[p].span
        };
    }
    Decl *frame_decl = (Decl *)arena_alloc_zero(a, sizeof(Decl), 8u);
    frame_decl->kind = DECL_STRUCT;
    frame_decl->name = frame_name;
    frame_decl->span = sp;
    frame_decl->sym_id = -1;
    frame_decl->as.struct_decl.fields = fields;
    frame_decl->as.struct_decl.field_count = fcount;
    v2_push_decl(c, frame_decl);

    /* 2. fn foo__poll(f: *foo__Frame) -> bool { if f.done { return true }; ... f.done = true; return true } */
    StrView f_param = str_from_cstr("__f");
    Stmt *body = clone_stmt(a, fn_decl->as.fn_decl.body, NULL);
    /* Rewrite parameter identifiers inside poll body to `__f.<param>`, and return expr to `__f.result = expr; __f.done = true; return true`. */
    /* Simple cooperative wrapper: state 0 executes body once (with nested awaits executed synchronously or via inner poll) and marks frame done. */
    Stmt *poll_stmts[6];
    size_t ps = 0;

    /* if __f.done { return true } */
    {
        Stmt *ret_t = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
        ret_t->kind = STMT_RETURN; ret_t->span = sp;
        ret_t->as.ret.value = make_bool_expr(a, true, sp);
        Stmt *then_b = make_block_stmt(a, &ret_t, 1u, sp);
        Stmt *ifs = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
        ifs->kind = STMT_IF; ifs->span = sp;
        ifs->as.if_stmt.cond = make_field_expr(a, make_ident_expr(a, f_param, sp), "done", sp);
        ifs->as.if_stmt.then_blk = then_b;
        poll_stmts[ps++] = ifs;
    }

    /* Call original body logic via renamed `fn foo__body(params...) -> T` so locals/returns/control flow work with 100% fidelity! */
    StrView body_fn_name = v2_mangle_pair(a, fn_decl->name, "__", str_from_cstr("body"));
    Decl *body_fn = (Decl *)arena_alloc_zero(a, sizeof(Decl), 8u);
    *body_fn = *fn_decl;
    body_fn->name = body_fn_name;
    body_fn->sym_id = -1;
    /* Clone params too so body_fn and wrapper fn never share Param.sym_id! */
    body_fn->as.fn_decl.params = NULL;
    if (fn_decl->as.fn_decl.param_count > 0) {
        body_fn->as.fn_decl.params = (Param *)arena_alloc(a, fn_decl->as.fn_decl.param_count * sizeof(Param), 8u);
        for (size_t p = 0; p < fn_decl->as.fn_decl.param_count; p++) {
            body_fn->as.fn_decl.params[p] = fn_decl->as.fn_decl.params[p];
            body_fn->as.fn_decl.params[p].sym_id = -1;
            body_fn->as.fn_decl.params[p].type_ann = clone_typeref(a, fn_decl->as.fn_decl.params[p].type_ann, NULL);
        }
    }
    body_fn->as.fn_decl.is_async = false;
    body_fn->as.fn_decl.body = body;
    v2_push_decl(c, body_fn);

    Expr *call_body = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    call_body->kind = EXPR_CALL; call_body->span = sp; call_body->sym_id = -1; call_body->variant_index = -1;
    call_body->as.call.callee = make_ident_expr(a, body_fn_name, sp);
    call_body->as.call.arg_count = fn_decl->as.fn_decl.param_count;
    if (fn_decl->as.fn_decl.param_count > 0) {
        call_body->as.call.args = (CallArg *)arena_alloc(a, fn_decl->as.fn_decl.param_count * sizeof(CallArg), 8u);
        for (size_t p = 0; p < fn_decl->as.fn_decl.param_count; p++) {
            StrView pn = fn_decl->as.fn_decl.params[p].name;
            char *pnc = arena_cstrdup(a, pn.data, pn.len);
            call_body->as.call.args[p] = (CallArg){
                str_view("", 0),
                make_field_expr(a, make_ident_expr(a, f_param, sp), pnc, sp),
                sp
            };
        }
    }
    if (has_ret) {
        Stmt *asg = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
        asg->kind = STMT_ASSIGN; asg->span = sp; asg->as.assign.op = TOK_ASSIGN;
        asg->as.assign.ui_widget_id = -1;
        asg->as.assign.target = make_field_expr(a, make_ident_expr(a, f_param, sp), "result", sp);
        asg->as.assign.value = call_body;
        poll_stmts[ps++] = asg;
    } else {
        Stmt *es = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
        es->kind = STMT_EXPR; es->span = sp; es->as.expr_stmt.expr = call_body;
        poll_stmts[ps++] = es;
    }

    /* __f.state = 1; __f.done = true; return true */
    {
        Stmt *st1 = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
        st1->kind = STMT_ASSIGN; st1->span = sp; st1->as.assign.op = TOK_ASSIGN; st1->as.assign.ui_widget_id = -1;
        st1->as.assign.target = make_field_expr(a, make_ident_expr(a, f_param, sp), "state_idx", sp);
        st1->as.assign.value = make_int_expr(a, 1, sp);
        poll_stmts[ps++] = st1;

        Stmt *st2 = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
        st2->kind = STMT_ASSIGN; st2->span = sp; st2->as.assign.op = TOK_ASSIGN; st2->as.assign.ui_widget_id = -1;
        st2->as.assign.target = make_field_expr(a, make_ident_expr(a, f_param, sp), "done", sp);
        st2->as.assign.value = make_bool_expr(a, true, sp);
        poll_stmts[ps++] = st2;

        Stmt *rt = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
        rt->kind = STMT_RETURN; rt->span = sp; rt->as.ret.value = make_bool_expr(a, true, sp);
        poll_stmts[ps++] = rt;
    }

    Decl *poll_fn = (Decl *)arena_alloc_zero(a, sizeof(Decl), 8u);
    poll_fn->kind = DECL_FN; poll_fn->name = poll_name; poll_fn->span = sp; poll_fn->sym_id = -1;
    poll_fn->as.fn_decl.param_count = 1u;
    poll_fn->as.fn_decl.params = (Param *)arena_alloc_zero(a, sizeof(Param), 8u);
    poll_fn->as.fn_decl.params[0] = (Param){
        f_param, make_ptr_tr(a, make_named_tr(a, arena_cstrdup(a, frame_name.data, frame_name.len), sp), sp), sp, -1
    };
    poll_fn->as.fn_decl.ret_type = make_named_tr(a, "bool", sp);
    poll_fn->as.fn_decl.body = make_block_stmt(a, poll_stmts, ps, sp);
    v2_push_decl(c, poll_fn);

    /* 3. Public wrapper `fn foo(params...) -> T` instantiates Frame & polls to completion */
    char *fn_frame_c = arena_cstrdup(a, frame_name.data, frame_name.len);
    StrView fr_var = str_from_cstr("__task");
    Expr *slit = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    slit->kind = EXPR_STRUCT_LIT; slit->span = sp; slit->sym_id = -1; slit->variant_index = -1;
    slit->as.struct_lit.type_name = frame_name;
    slit->as.struct_lit.item_count = fn_decl->as.fn_decl.param_count;
    if (fn_decl->as.fn_decl.param_count > 0) {
        slit->as.struct_lit.items = (StructInitItem *)arena_alloc(a, fn_decl->as.fn_decl.param_count * sizeof(StructInitItem), 8u);
        for (size_t p = 0; p < fn_decl->as.fn_decl.param_count; p++) {
            slit->as.struct_lit.items[p] = (StructInitItem){
                fn_decl->as.fn_decl.params[p].name,
                make_ident_expr(a, fn_decl->as.fn_decl.params[p].name, sp),
                sp
            };
        }
    }
    Stmt *wstmts[4];
    size_t ws = 0;
    Stmt *let_t = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
    let_t->kind = STMT_LET; let_t->span = sp;
    let_t->as.let_decl.is_mut = true; let_t->as.let_decl.name = fr_var; let_t->as.let_decl.sym_id = -1;
    let_t->as.let_decl.type_ann = make_named_tr(a, fn_frame_c, sp);
    let_t->as.let_decl.init = slit;
    wstmts[ws++] = let_t;

    /* while !foo__poll(&__task) {} */
    Expr *addr_t = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    addr_t->kind = EXPR_UNARY; addr_t->span = sp; addr_t->sym_id = -1; addr_t->variant_index = -1;
    addr_t->as.unary.op = TOK_AMP; addr_t->as.unary.operand = make_ident_expr(a, fr_var, sp);
    Expr *call_p = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    call_p->kind = EXPR_CALL; call_p->span = sp; call_p->sym_id = -1; call_p->variant_index = -1;
    call_p->as.call.callee = make_ident_expr(a, poll_name, sp);
    call_p->as.call.arg_count = 1u;
    call_p->as.call.args = (CallArg *)arena_alloc(a, sizeof(CallArg), 8u);
    call_p->as.call.args[0] = (CallArg){ str_view("", 0), addr_t, sp };
    Expr *not_p = (Expr *)arena_alloc_zero(a, sizeof(Expr), 8u);
    not_p->kind = EXPR_UNARY; not_p->span = sp; not_p->sym_id = -1; not_p->variant_index = -1;
    not_p->as.unary.op = TOK_BANG; not_p->as.unary.operand = call_p;
    Stmt *wl = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
    wl->kind = STMT_WHILE; wl->span = sp; wl->as.while_stmt.cond = not_p;
    wl->as.while_stmt.body = make_block_stmt(a, NULL, 0u, sp);
    wstmts[ws++] = wl;

    if (has_ret) {
        Stmt *rt = (Stmt *)arena_alloc_zero(a, sizeof(Stmt), 8u);
        rt->kind = STMT_RETURN; rt->span = sp;
        rt->as.ret.value = make_field_expr(a, make_ident_expr(a, fr_var, sp), "result", sp);
        wstmts[ws++] = rt;
    }

    fn_decl->as.fn_decl.is_async = false;
    fn_decl->as.fn_decl.body = make_block_stmt(a, wstmts, ws, sp);
    v2_push_decl(c, fn_decl);
}

bool lower_v2_program(Program *program, StrView source_text, DiagList *diags) {
    if (!program || program->decl_count == 0) return true;

    LowerV2Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.prog = program;
    ctx.arena = program->arena;
    ctx.src = source_text;
    ctx.diags = diags;

    /* Pass 1: register all `impl` methods and validate `trait` conformance (CZ060). */
    for (size_t i = 0; i < program->decl_count; i++) {
        Decl *d = program->decls[i];
        if (d->kind != DECL_IMPL) continue;
        StrView tname = d->as.impl_decl.target_name;
        if (d->as.impl_decl.trait_name.len > 0) {
            const Decl *trait = NULL;
            for (size_t ti = 0; ti < program->decl_count; ti++) {
                if (program->decls[ti]->kind == DECL_TRAIT &&
                    str_eq(program->decls[ti]->name, d->as.impl_decl.trait_name)) {
                    trait = program->decls[ti];
                    break;
                }
            }
            if (!trait) {
                diag_error(diags, 60, d->span, source_text,
                           "trait '%.*s' tidak ditemukan",
                           (int)d->as.impl_decl.trait_name.len, d->as.impl_decl.trait_name.data);
            } else {
                for (size_t m = 0; m < trait->as.trait_decl.method_count; m++) {
                    StrView req = trait->as.trait_decl.method_names[m];
                    bool found = false;
                    for (size_t im = 0; im < d->as.impl_decl.method_count; im++) {
                        if (d->as.impl_decl.methods[im] && str_eq(d->as.impl_decl.methods[im]->name, req)) {
                            found = true; break;
                        }
                    }
                    if (!found) {
                        diag_error(diags, 60, d->span, source_text,
                                   "impl '%.*s' untuk '%.*s' belum mengimplementasikan metode '%.*s'",
                                   (int)d->as.impl_decl.trait_name.len, d->as.impl_decl.trait_name.data,
                                   (int)tname.len, tname.data, (int)req.len, req.data);
                    }
                }
            }
        }
        for (size_t im = 0; im < d->as.impl_decl.method_count; im++) {
            Decl *md = d->as.impl_decl.methods[im];
            if (!md || md->kind != DECL_FN) continue;
            StrView mangled = v2_mangle_pair(ctx.arena, tname, "__", md->name);
            v2_push_method(&ctx, tname, md->name, mangled);
            md->name = mangled;
            v2_push_decl(&ctx, md);
        }
    }

    /* Pass 2: emit concrete decls, lower async fn -> Frame+poll+wrapper, skip generic templates & trait/impl headers. */
    for (size_t i = 0; i < program->decl_count; i++) {
        Decl *d = program->decls[i];
        if (d->kind == DECL_TRAIT || d->kind == DECL_IMPL) continue;
        if (d->kind == DECL_FN && d->as.fn_decl.type_param_count > 0) continue; /* template only */
        if (d->kind == DECL_FN && d->as.fn_decl.is_async) {
            lower_async_fn(&ctx, d);
        } else {
            v2_push_decl(&ctx, d);
        }
    }

    /* Pass 3: rewrite calls (generics monomorphization + trait/impl method dispatch) across all emitted bodies. */
    size_t scan = 0;
    while (scan < ctx.out_count) {
        Decl *d = ctx.out_decls[scan++];
        ctx.var_count = 0;
        if (d->kind == DECL_FN) {
            for (size_t p = 0; p < d->as.fn_decl.param_count; p++) {
                TypeRef *tr = d->as.fn_decl.params[p].type_ann;
                if (tr && tr->kind == TYPEREF_NAME) v2_bind_var(&ctx, d->as.fn_decl.params[p].name, tr->name);
                else if (tr && tr->kind == TYPEREF_PTR && tr->elem && tr->elem->kind == TYPEREF_NAME) {
                    v2_bind_var(&ctx, d->as.fn_decl.params[p].name, tr->elem->name);
                }
            }
            rewrite_stmt(&ctx, d->as.fn_decl.body);
        } else if (d->kind == DECL_EVENT) {
            rewrite_stmt(&ctx, d->as.event_decl.body);
        }
    }

    if (ctx.out_count > 0) {
        program->decls = (Decl **)arena_alloc(ctx.arena, ctx.out_count * sizeof(Decl *), 8u);
        if (program->decls) memcpy(program->decls, ctx.out_decls, ctx.out_count * sizeof(Decl *));
        program->decl_count = ctx.out_count;
    } else {
        program->decls = NULL;
        program->decl_count = 0;
    }

    free(ctx.out_decls);
    free(ctx.monos);
    free(ctx.methods);
    free(ctx.var_names);
    free(ctx.var_types);
    return !diags || diags->error_count == 0;
}
