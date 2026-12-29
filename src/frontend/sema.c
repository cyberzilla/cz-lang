#include "sema.h"
#include "lower_v2.h"

#include <stdlib.h>
#include <string.h>

typedef struct ScopeEntry {
    StrView name;
    int32_t sym_id;
} ScopeEntry;

typedef struct Scope {
    struct Scope *parent;
    ScopeEntry *entries;
    size_t count;
    size_t cap;
} Scope;

typedef struct SemaCtx {
    SemaResult *res;
    const Program *program;
    const CziDoc *ui_doc;
    StrView source_text;
    DiagList *diags;
    Scope *scope;
    Scope *global;
    Type *cur_ret_type;
    int32_t cur_fn_id;
    uint32_t loop_depth;
} SemaCtx;

static uint32_t align_up_u32(uint32_t v, uint32_t align) {
    if (align <= 1u) return v;
    uint32_t mask = align - 1u;
    return (v + mask) & ~mask;
}

static Type *make_type(Arena *arena, TypeKind kind, uint32_t size, uint32_t align, bool is_signed, Type *elem) {
    Type *t = (Type *)arena_alloc_zero(arena, sizeof(Type), 8u);
    if (!t) return NULL;
    t->kind = kind;
    t->size = size;
    t->align = align;
    t->is_signed = is_signed;
    t->elem = elem;
    t->layout_state = 2u;
    return t;
}

static uint32_t target_ptr_size(const SemaCtx *ctx) {
    if (ctx && ctx->res && ctx->res->target_arch &&
        (strcmp(ctx->res->target_arch, "wasm32") == 0 || strcmp(ctx->res->target_arch, "x86") == 0)) {
        return 4u;
    }
    return 8u;
}

static Type *make_ptr_type(SemaCtx *ctx, Type *elem) {
    uint32_t psz = target_ptr_size(ctx);
    return make_type(ctx->res->arena, TY_TYPED_PTR, psz, psz, false, elem);
}

static Type *make_slice_type(SemaCtx *ctx, Type *elem) {
    uint32_t psz = target_ptr_size(ctx);
    return make_type(ctx->res->arena, TY_SLICE, psz * 2u, psz, false, elem);
}

static Type *make_array_type(SemaCtx *ctx, Type *elem, uint32_t len) {
    Type *t = make_type(ctx->res->arena, TY_ARRAY, elem->size * len, elem->align, false, elem);
    t->array_len = len;
    return t;
}

static void cache_generic(SemaResult *r, Type *t) {
    if (r->generic_count == r->generic_cap) {
        size_t new_cap = r->generic_cap ? r->generic_cap * 2u : 8u;
        Type **grown = (Type **)realloc(r->generic_cache, new_cap * sizeof(Type *));
        if (!grown) return;
        r->generic_cache = grown;
        r->generic_cap = new_cap;
    }
    r->generic_cache[r->generic_count++] = t;
}

static Type *get_option_type(SemaCtx *ctx, Type *elem) {
    SemaResult *r = ctx->res;
    for (size_t i = 0; i < r->generic_count; i++) {
        Type *c = r->generic_cache[i];
        if (c->enum_builtin == 1u && type_eq(c->type_arg0, elem)) return c;
    }
    Type *et = (Type *)arena_alloc_zero(r->arena, sizeof(Type), 8u);
    et->kind = TY_ENUM;
    et->name = str_from_cstr("Option");
    et->enum_builtin = 1u;
    et->type_arg0 = elem;
    et->variant_count = 2u;
    et->variants = (EnumVariant *)arena_alloc_zero(r->arena, 2u * sizeof(EnumVariant), 8u);

    uint32_t max_align = 4u;
    if (elem->align > max_align) max_align = elem->align;
    uint32_t payload_off = align_up_u32(4u, max_align);
    uint32_t total = align_up_u32(payload_off + elem->size, max_align);

    et->payload_off = payload_off;
    et->align = max_align;
    et->size = total;
    et->layout_state = 2u;

    /* Variant 0: None */
    et->variants[0].name = str_from_cstr("None");
    et->variants[0].tag = 0u;
    et->variants[0].payload_count = 0u;

    /* Variant 1: Some(T) */
    et->variants[1].name = str_from_cstr("Some");
    et->variants[1].tag = 1u;
    et->variants[1].payload_count = 1u;
    et->variants[1].payload_types = (Type **)arena_alloc(r->arena, sizeof(Type *), 8u);
    et->variants[1].payload_offsets = (uint32_t *)arena_alloc(r->arena, sizeof(uint32_t), 4u);
    et->variants[1].payload_types[0] = elem;
    et->variants[1].payload_offsets[0] = payload_off;

    cache_generic(r, et);
    return et;
}

static Type *get_result_type(SemaCtx *ctx, Type *ok_ty, Type *err_ty) {
    SemaResult *r = ctx->res;
    for (size_t i = 0; i < r->generic_count; i++) {
        Type *c = r->generic_cache[i];
        if (c->enum_builtin == 2u && type_eq(c->type_arg0, ok_ty) && type_eq(c->type_arg1, err_ty)) {
            return c;
        }
    }
    Type *et = (Type *)arena_alloc_zero(r->arena, sizeof(Type), 8u);
    et->kind = TY_ENUM;
    et->name = str_from_cstr("Result");
    et->enum_builtin = 2u;
    et->type_arg0 = ok_ty;
    et->type_arg1 = err_ty;
    et->variant_count = 2u;
    et->variants = (EnumVariant *)arena_alloc_zero(r->arena, 2u * sizeof(EnumVariant), 8u);

    uint32_t max_align = 4u;
    if (ok_ty->align > max_align) max_align = ok_ty->align;
    if (err_ty->align > max_align) max_align = err_ty->align;
    uint32_t max_sz = ok_ty->size > err_ty->size ? ok_ty->size : err_ty->size;
    uint32_t payload_off = align_up_u32(4u, max_align);
    uint32_t total = align_up_u32(payload_off + max_sz, max_align);

    et->payload_off = payload_off;
    et->align = max_align;
    et->size = total;
    et->layout_state = 2u;

    /* Variant 0: Ok(T) */
    et->variants[0].name = str_from_cstr("Ok");
    et->variants[0].tag = 0u;
    et->variants[0].payload_count = 1u;
    et->variants[0].payload_types = (Type **)arena_alloc(r->arena, sizeof(Type *), 8u);
    et->variants[0].payload_offsets = (uint32_t *)arena_alloc(r->arena, sizeof(uint32_t), 4u);
    et->variants[0].payload_types[0] = ok_ty;
    et->variants[0].payload_offsets[0] = payload_off;

    /* Variant 1: Err(E) */
    et->variants[1].name = str_from_cstr("Err");
    et->variants[1].tag = 1u;
    et->variants[1].payload_count = 1u;
    et->variants[1].payload_types = (Type **)arena_alloc(r->arena, sizeof(Type *), 8u);
    et->variants[1].payload_offsets = (uint32_t *)arena_alloc(r->arena, sizeof(uint32_t), 4u);
    et->variants[1].payload_types[0] = err_ty;
    et->variants[1].payload_offsets[0] = payload_off;

    cache_generic(r, et);
    return et;
}

bool type_is_int(const Type *t) {
    if (!t) return false;
    switch (t->kind) {
        case TY_I8: case TY_U8: case TY_I16: case TY_U16:
        case TY_I32: case TY_U32: case TY_I64: case TY_U64:
        case TY_ISIZE: case TY_USIZE:
            return true;
        default:
            return false;
    }
}

bool type_is_float(const Type *t) {
    return t && (t->kind == TY_F32 || t->kind == TY_F64);
}

bool type_is_ptr(const Type *t) {
    return t && (t->kind == TY_PTR || t->kind == TY_TYPED_PTR);
}

bool type_is_aggregate(const Type *t) {
    return t && (t->kind == TY_STR || t->kind == TY_SLICE ||
                 t->kind == TY_ARRAY || t->kind == TY_STRUCT || t->kind == TY_ENUM);
}

bool type_needs_indirect_abi(const Type *t) {
    if (!type_is_aggregate(t)) return false;
    return t->size != 1u && t->size != 2u && t->size != 4u && t->size != 8u;
}

bool type_eq(const Type *a, const Type *b) {
    if (!a || !b) return false;
    if (a->kind != b->kind) return false;
    if (a->kind == TY_TYPED_PTR || a->kind == TY_SLICE) return type_eq(a->elem, b->elem);
    if (a->kind == TY_ARRAY) return a->array_len == b->array_len && type_eq(a->elem, b->elem);
    if (a->kind == TY_STRUCT || a->kind == TY_ENUM) return a == b;
    return true;
}

const char *type_debug_name(const Type *t, StrBuf *scratch) {
    if (!t) return "<null>";
    switch (t->kind) {
        case TY_ERROR: return "<error>";
        case TY_VOID:  return "void";
        case TY_BOOL:  return "bool";
        case TY_I8:    return "i8";
        case TY_U8:    return "u8";
        case TY_I16:   return "i16";
        case TY_U16:   return "u16";
        case TY_I32:   return "i32";
        case TY_U32:   return "u32";
        case TY_I64:   return "i64";
        case TY_U64:   return "u64";
        case TY_ISIZE: return "isize";
        case TY_USIZE: return "usize";
        case TY_F32:   return "f32";
        case TY_F64:   return "f64";
        case TY_STR:   return "str";
        case TY_PTR:   return "ptr";
        case TY_NULL:  return "null";
        case TY_TYPED_PTR:
            if (scratch) {
                strbuf_clear(scratch);
                strbuf_push_char(scratch, '*');
                strbuf_push_cstr(scratch, type_debug_name(t->elem, NULL));
                return scratch->data ? scratch->data : "*T";
            }
            return "*T";
        case TY_SLICE:
            if (scratch) {
                strbuf_clear(scratch);
                strbuf_push_cstr(scratch, "[]");
                strbuf_push_cstr(scratch, type_debug_name(t->elem, NULL));
                return scratch->data ? scratch->data : "[]T";
            }
            return "[]T";
        case TY_ARRAY:
            if (scratch) {
                strbuf_clear(scratch);
                strbuf_push_fmt(scratch, "[%u]%s", t->array_len, type_debug_name(t->elem, NULL));
                return scratch->data ? scratch->data : "[N]T";
            }
            return "[N]T";
        case TY_STRUCT:
        case TY_ENUM:
            if (scratch) {
                strbuf_clear(scratch);
                strbuf_push_view(scratch, t->name);
                return scratch->data ? scratch->data : "type";
            }
            return t->kind == TY_STRUCT ? "struct" : "enum";
    }
    return "<unknown>";
}

static bool type_assignable(const Type *dst, const Type *src) {
    if (!dst || !src) return false;
    if (dst->kind == TY_ERROR || src->kind == TY_ERROR) return true;
    if (type_eq(dst, src)) return true;
    if (src->kind == TY_NULL && type_is_ptr(dst)) return true;
    return false;
}

static bool types_comparable_eq(const Type *a, const Type *b) {
    if (!a || !b) return false;
    if (a->kind == TY_ERROR || b->kind == TY_ERROR) return true;
    if (type_eq(a, b)) return !type_is_aggregate(a);
    if ((a->kind == TY_NULL && type_is_ptr(b)) || (b->kind == TY_NULL && type_is_ptr(a))) return true;
    return false;
}

static Scope *scope_push(SemaCtx *ctx) {
    Scope *s = (Scope *)calloc(1u, sizeof(Scope));
    if (!s) return NULL;
    s->parent = ctx->scope;
    ctx->scope = s;
    return s;
}

static void scope_pop(SemaCtx *ctx, bool check_unused) {
    Scope *s = ctx->scope;
    if (!s) return;
    if (check_unused && ctx->diags) {
        for (size_t i = 0; i < s->count; i++) {
            Symbol *sym = &ctx->res->symbols[s->entries[i].sym_id];
            if (sym->kind == SYM_VAR && !sym->is_used) {
                if (sym->name.len == 0 || sym->name.data[0] != '_') {
                    diag_warn(ctx->diags, 100, sym->span, ctx->source_text,
                              "variabel lokal '%.*s' tidak pernah digunakan",
                              (int)sym->name.len, sym->name.data);
                }
            }
        }
    }
    ctx->scope = s->parent;
    free(s->entries);
    free(s);
}

static int32_t scope_lookup_local(const Scope *s, StrView name) {
    for (size_t i = 0; i < s->count; i++) {
        if (str_eq(s->entries[i].name, name)) return s->entries[i].sym_id;
    }
    return -1;
}

static int32_t scope_lookup(const SemaCtx *ctx, StrView name) {
    for (Scope *s = ctx->scope; s; s = s->parent) {
        int32_t id = scope_lookup_local(s, name);
        if (id >= 0) return id;
    }
    return -1;
}

static bool scope_bind(SemaCtx *ctx, Scope *s, StrView name, int32_t sym_id, SourceSpan span) {
    if (scope_lookup_local(s, name) >= 0) {
        diag_error(ctx->diags, 22, span, ctx->source_text,
                   "duplikasi deklarasi simbol '%.*s' dalam scope yang sama",
                   (int)name.len, name.data);
        return false;
    }
    if (s->parent && s->parent->parent != NULL) {
        for (Scope *p = s->parent; p && p->parent; p = p->parent) {
            if (scope_lookup_local(p, name) >= 0) {
                diag_warn(ctx->diags, 103, span, ctx->source_text,
                          "variabel '%.*s' menutupi deklarasi di scope luar",
                          (int)name.len, name.data);
                break;
            }
        }
    }
    if (s->count == s->cap) {
        size_t new_cap = s->cap ? s->cap * 2u : 8u;
        ScopeEntry *grown = (ScopeEntry *)realloc(s->entries, new_cap * sizeof(ScopeEntry));
        if (!grown) return false;
        s->entries = grown;
        s->cap = new_cap;
    }
    s->entries[s->count].name = name;
    s->entries[s->count].sym_id = sym_id;
    s->count++;
    return true;
}

static int32_t add_symbol(SemaCtx *ctx, Symbol sym) {
    SemaResult *r = ctx->res;
    if (r->symbol_count == r->symbol_cap) {
        size_t new_cap = r->symbol_cap ? r->symbol_cap * 2u : 32u;
        Symbol *grown = (Symbol *)realloc(r->symbols, new_cap * sizeof(Symbol));
        if (!grown) return -1;
        r->symbols = grown;
        r->symbol_cap = new_cap;
    }
    sym.id = (int32_t)r->symbol_count;
    r->symbols[r->symbol_count++] = sym;
    return sym.id;
}

static Type *resolve_typeref(SemaCtx *ctx, const TypeRef *tr);
static void ensure_type_layout(SemaCtx *ctx, Type *t);

static void finalize_struct_layout(SemaCtx *ctx, const Decl *d, Type *st) {
    if (st->layout_state == 2u) return;
    if (st->layout_state == 1u) {
        diag_error(ctx->diags, 27, d->span, ctx->source_text,
                   "siklus definisi struct rekursif pada '%.*s' (gunakan pointer '*T')",
                   (int)d->name.len, d->name.data);
        st->size = 0; st->align = 1; st->layout_state = 2u;
        return;
    }
    st->layout_state = 1u;
    size_t fc = d->as.struct_decl.field_count;
    st->field_count = (uint32_t)fc;
    if (fc > 0) {
        st->fields = (StructField *)arena_alloc_zero(ctx->res->arena, fc * sizeof(StructField), 8u);
    }
    uint32_t offset = 0, max_align = 1u;
    for (size_t i = 0; i < fc; i++) {
        const StructFieldDecl *fd = &d->as.struct_decl.fields[i];
        for (size_t j = 0; j < i; j++) {
            if (str_eq(st->fields[j].name, fd->name)) {
                diag_error(ctx->diags, 22, fd->span, ctx->source_text,
                           "duplikasi field '%.*s' pada struct '%.*s'",
                           (int)fd->name.len, fd->name.data, (int)d->name.len, d->name.data);
                break;
            }
        }
        Type *ft = resolve_typeref(ctx, fd->type_ann);
        if (ft->kind == TY_VOID) {
            diag_error(ctx->diags, 27, fd->span, ctx->source_text, "field struct tidak boleh bertipe 'void'");
            ft = ctx->res->ty_error;
        }
        ensure_type_layout(ctx, ft);
        if (!d->as.struct_decl.is_packed) {
            offset = align_up_u32(offset, ft->align);
            if (ft->align > max_align) max_align = ft->align;
        }
        st->fields[i].name = fd->name;
        st->fields[i].type = ft;
        st->fields[i].offset = offset;
        offset += ft->size;
    }
    st->is_packed = d->as.struct_decl.is_packed;
    if (st->is_packed) { st->align = 1u; st->size = offset; }
    else               { st->align = max_align; st->size = align_up_u32(offset, max_align); }
    st->layout_state = 2u;
}

static void finalize_enum_layout(SemaCtx *ctx, const Decl *d, Type *et) {
    if (et->layout_state == 2u) return;
    if (et->layout_state == 1u) {
        diag_error(ctx->diags, 27, d->span, ctx->source_text,
                   "siklus definisi enum rekursif pada '%.*s' (gunakan pointer '*T')",
                   (int)d->name.len, d->name.data);
        et->size = 4; et->align = 4; et->layout_state = 2u;
        return;
    }
    et->layout_state = 1u;
    size_t vc = d->as.enum_decl.variant_count;
    et->variant_count = (uint32_t)vc;
    if (vc > 0) {
        et->variants = (EnumVariant *)arena_alloc_zero(ctx->res->arena, vc * sizeof(EnumVariant), 8u);
    }

    uint32_t max_align = 4u;
    uint32_t max_payload = 0u;
    for (size_t i = 0; i < vc; i++) {
        const EnumVariantDecl *vd = &d->as.enum_decl.variants[i];
        for (size_t j = 0; j < i; j++) {
            if (str_eq(et->variants[j].name, vd->name)) {
                diag_error(ctx->diags, 22, vd->span, ctx->source_text,
                           "duplikasi varian '%.*s' pada enum '%.*s'",
                           (int)vd->name.len, vd->name.data, (int)d->name.len, d->name.data);
                break;
            }
        }
        EnumVariant *ev = &et->variants[i];
        ev->name = vd->name;
        ev->tag = (uint32_t)i;
        ev->payload_count = (uint32_t)vd->payload_count;
        if (vd->payload_count > 0) {
            ev->payload_types = (Type **)arena_alloc(ctx->res->arena, vd->payload_count * sizeof(Type *), 8u);
            ev->payload_offsets = (uint32_t *)arena_alloc(ctx->res->arena, vd->payload_count * sizeof(uint32_t), 4u);
            uint32_t off = 0;
            for (size_t p = 0; p < vd->payload_count; p++) {
                Type *pt = resolve_typeref(ctx, vd->payload_types[p]);
                ensure_type_layout(ctx, pt);
                if (pt->align > max_align) max_align = pt->align;
                off = align_up_u32(off, pt->align);
                ev->payload_types[p] = pt;
                ev->payload_offsets[p] = off; /* adjusted below once payload_off known */
                off += pt->size;
            }
            if (off > max_payload) max_payload = off;
        }
    }

    uint32_t payload_off = align_up_u32(4u, max_align);
    for (size_t i = 0; i < vc; i++) {
        for (uint32_t p = 0; p < et->variants[i].payload_count; p++) {
            et->variants[i].payload_offsets[p] += payload_off;
        }
    }
    et->payload_off = payload_off;
    et->align = max_align;
    et->size = align_up_u32(payload_off + max_payload, max_align);
    et->layout_state = 2u;
}

static void ensure_type_layout(SemaCtx *ctx, Type *t) {
    if (!t || t->layout_state == 2u) return;
    for (size_t k = 0; k < ctx->program->decl_count; k++) {
        const Decl *kd = ctx->program->decls[k];
        if (kd->sym_id < 0 || ctx->res->symbols[kd->sym_id].type != t) continue;
        if (kd->kind == DECL_STRUCT) finalize_struct_layout(ctx, kd, t);
        else if (kd->kind == DECL_ENUM) finalize_enum_layout(ctx, kd, t);
        break;
    }
}

static int32_t find_enum_variant(const Type *et, StrView name) {
    if (!et || et->kind != TY_ENUM) return -1;
    for (uint32_t i = 0; i < et->variant_count; i++) {
        if (str_eq(et->variants[i].name, name)) return (int32_t)i;
    }
    return -1;
}

static Type *resolve_typeref(SemaCtx *ctx, const TypeRef *tr) {
    if (!tr) return ctx->res->ty_void;
    if (tr->kind == TYPEREF_PTR) {
        Type *elem = resolve_typeref(ctx, tr->elem);
        if (!elem || elem->kind == TY_ERROR) return ctx->res->ty_error;
        if (elem->kind == TY_VOID) {
            diag_error(ctx->diags, 27, tr->span, ctx->source_text,
                       "gunakan 'ptr' untuk pointer tak bertipe, bukan '*void'");
            return ctx->res->ty_error;
        }
        return make_ptr_type(ctx, elem);
    }
    if (tr->kind == TYPEREF_OPTIONAL) {
        Type *elem = resolve_typeref(ctx, tr->elem);
        if (!elem || elem->kind == TY_ERROR) return ctx->res->ty_error;
        ensure_type_layout(ctx, elem);
        return get_option_type(ctx, elem);
    }
    if (tr->kind == TYPEREF_GENERIC) {
        if (str_eq_cstr(tr->name, "Option")) {
            if (tr->type_arg_count != 1u) {
                diag_error(ctx->diags, 27, tr->span, ctx->source_text, "Option<T> membutuhkan tepat 1 argumen tipe");
                return ctx->res->ty_error;
            }
            Type *t0 = resolve_typeref(ctx, tr->type_args[0]);
            if (t0->kind == TY_ERROR) return ctx->res->ty_error;
            ensure_type_layout(ctx, t0);
            return get_option_type(ctx, t0);
        }
        if (str_eq_cstr(tr->name, "Result")) {
            if (tr->type_arg_count != 2u) {
                diag_error(ctx->diags, 27, tr->span, ctx->source_text, "Result<T, E> membutuhkan tepat 2 argumen tipe");
                return ctx->res->ty_error;
            }
            Type *t0 = resolve_typeref(ctx, tr->type_args[0]);
            Type *t1 = resolve_typeref(ctx, tr->type_args[1]);
            if (t0->kind == TY_ERROR || t1->kind == TY_ERROR) return ctx->res->ty_error;
            ensure_type_layout(ctx, t0);
            ensure_type_layout(ctx, t1);
            return get_result_type(ctx, t0, t1);
        }
        diag_error(ctx->diags, 27, tr->span, ctx->source_text,
                   "tipe generik '%.*s' tidak dikenal (gunakan Option atau Result)",
                   (int)tr->name.len, tr->name.data);
        return ctx->res->ty_error;
    }
    if (tr->kind == TYPEREF_SLICE) {
        Type *elem = resolve_typeref(ctx, tr->elem);
        if (!elem || elem->kind == TY_ERROR) return ctx->res->ty_error;
        if (elem->kind == TY_VOID) {
            diag_error(ctx->diags, 27, tr->span, ctx->source_text, "slice tidak boleh berelemen 'void'");
            return ctx->res->ty_error;
        }
        return make_slice_type(ctx, elem);
    }
    if (tr->kind == TYPEREF_ARRAY) {
        Type *elem = resolve_typeref(ctx, tr->elem);
        if (!elem || elem->kind == TY_ERROR) return ctx->res->ty_error;
        if (elem->kind == TY_VOID) {
            diag_error(ctx->diags, 27, tr->span, ctx->source_text, "array tidak boleh berelemen 'void'");
            return ctx->res->ty_error;
        }
        if (tr->array_len == 0 || tr->array_len > 1048576u) {
            diag_error(ctx->diags, 28, tr->span, ctx->source_text, "panjang array harus di antara 1 dan 1048576");
            return ctx->res->ty_error;
        }
        ensure_type_layout(ctx, elem);
        return make_array_type(ctx, elem, (uint32_t)tr->array_len);
    }

    StrView n = tr->name;
    if (str_eq_cstr(n, "void"))  return ctx->res->ty_void;
    if (str_eq_cstr(n, "bool"))  return ctx->res->ty_bool;
    if (str_eq_cstr(n, "i8"))    return ctx->res->ty_i8;
    if (str_eq_cstr(n, "u8"))    return ctx->res->ty_u8;
    if (str_eq_cstr(n, "i16"))   return ctx->res->ty_i16;
    if (str_eq_cstr(n, "u16"))   return ctx->res->ty_u16;
    if (str_eq_cstr(n, "i32"))   return ctx->res->ty_i32;
    if (str_eq_cstr(n, "u32"))   return ctx->res->ty_u32;
    if (str_eq_cstr(n, "i64"))   return ctx->res->ty_i64;
    if (str_eq_cstr(n, "u64"))   return ctx->res->ty_u64;
    if (str_eq_cstr(n, "isize")) return ctx->res->ty_isize;
    if (str_eq_cstr(n, "usize")) return ctx->res->ty_usize;
    if (str_eq_cstr(n, "f32"))   return ctx->res->ty_f32;
    if (str_eq_cstr(n, "f64"))   return ctx->res->ty_f64;
    if (str_eq_cstr(n, "str"))   return ctx->res->ty_str;
    if (str_eq_cstr(n, "ptr"))   return ctx->res->ty_ptr;

    int32_t sym_id = scope_lookup_local(ctx->global, n);
    if (sym_id >= 0 && ctx->res->symbols[sym_id].kind == SYM_TYPE) {
        return ctx->res->symbols[sym_id].type;
    }
    diag_error(ctx->diags, 27, tr->span, ctx->source_text, "tipe '%.*s' tidak dikenal", (int)n.len, n.data);
    return ctx->res->ty_error;
}

static bool parse_u64_literal(StrView raw, uint64_t *out_val) {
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

static bool parse_f64_literal(StrView raw, double *out_val) {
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

static bool check_int_range(SemaCtx *ctx, StrView raw, bool is_neg, Type *target, SourceSpan span, uint64_t *out_mag) {
    uint64_t mag = 0;
    if (!parse_u64_literal(raw, &mag)) {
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

static Type *check_expr(SemaCtx *ctx, Expr *e, Type *expected);

static bool is_lvalue(const SemaCtx *ctx, const Expr *e, bool *out_mutable) {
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
            return is_lvalue(ctx, e->as.field.object, out_mutable);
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
            return is_lvalue(ctx, e->as.index.object, out_mutable);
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
        Type *act = check_expr(ctx, e->as.call.args[i].value, exp);
        if (exp && !type_assignable(exp, act)) {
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

    /* Note: module-prefixed calls (e.g. fs.open) resolve seamlessly via global scope. */
    if (callee->kind == EXPR_FIELD && callee->as.field.object &&
        callee->as.field.object->kind == EXPR_IDENT) {
        int32_t tsym = scope_lookup_local(ctx->global, callee->as.field.object->as.ident.name);
        if (tsym >= 0 && ctx->res->symbols[tsym].kind == SYM_TYPE &&
            ctx->res->symbols[tsym].type->kind == TY_ENUM) {
            Type *et = ctx->res->symbols[tsym].type;
            int32_t vidx = find_enum_variant(et, callee->as.field.field);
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
                int32_t fn_id = scope_lookup_local(ctx->global, callee->as.field.field);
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
                            Type *act = check_expr(ctx, e->as.call.args[ai].value, exp);
                            if (exp && !type_assignable(exp, act)) {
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

    int32_t sym_id = scope_lookup(ctx, name);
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
        Type *act = check_expr(ctx, arg->value, exp);
        if (exp && !type_assignable(exp, act)) {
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

static Type *check_expr(SemaCtx *ctx, Expr *e, Type *expected) {
    if (!e) return ctx->res->ty_error;
    Type *t = ctx->res->ty_error;

    switch (e->kind) {
        case EXPR_INT:
            t = (expected && type_is_int(expected)) ? expected : ctx->res->ty_i64;
            check_int_range(ctx, e->as.int_lit.raw, false, t, e->span, NULL);
            break;
        case EXPR_FLOAT: {
            t = (expected && type_is_float(expected)) ? expected : ctx->res->ty_f64;
            double dummy = 0.0;
            if (!parse_f64_literal(e->as.float_lit.raw, &dummy)) {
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
                Type *et = check_expr(ctx, pt->expr, NULL);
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
            Type *inner = check_expr(ctx, e->as.unary.operand, NULL);
            e->resolved_type = inner;
            return inner;
        }
        case EXPR_SIZEOF:
            e->as.sizeof_expr.resolved_target = resolve_typeref(ctx, e->as.sizeof_expr.target);
            if (e->as.sizeof_expr.resolved_target) ensure_type_layout(ctx, e->as.sizeof_expr.resolved_target);
            t = ctx->res->ty_usize;
            break;
        case EXPR_STRUCT_LIT: {
            bool is_str_lit = str_eq_cstr(e->as.struct_lit.type_name, "str");
            int32_t sym_id = is_str_lit ? -1 : scope_lookup_local(ctx->global, e->as.struct_lit.type_name);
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
                    check_expr(ctx, it->value, NULL);
                    continue;
                }
                Type *vt = check_expr(ctx, it->value, ft);
                if (!type_assignable(ft, vt)) {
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
            int32_t sym_id = scope_lookup(ctx, e->as.ident.name);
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
                    check_int_range(ctx, e->as.unary.operand->as.int_lit.raw, true, t, e->span, NULL);
                    e->as.unary.operand->resolved_type = t;
                } else if (e->as.unary.operand && e->as.unary.operand->kind == EXPR_FLOAT) {
                    t = (expected && type_is_float(expected)) ? expected : ctx->res->ty_f64;
                    e->as.unary.operand->resolved_type = t;
                } else {
                    Type *op_t = check_expr(ctx, e->as.unary.operand, expected);
                    if (op_t->kind == TY_ERROR) t = ctx->res->ty_error;
                    else if (type_is_float(op_t) || (type_is_int(op_t) && op_t->is_signed)) t = op_t;
                    else {
                        diag_error(ctx->diags, 29, e->span, ctx->source_text,
                                   "operator '-' unary hanya valid untuk integer bertanda atau float");
                        t = ctx->res->ty_error;
                    }
                }
            } else if (op == TOK_BANG) {
                Type *op_t = check_expr(ctx, e->as.unary.operand, ctx->res->ty_bool);
                if (op_t->kind != TY_ERROR && op_t->kind != TY_BOOL) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text, "operator '!' hanya valid untuk 'bool'");
                    t = ctx->res->ty_error;
                } else t = ctx->res->ty_bool;
            } else if (op == TOK_TILDE) {
                Type *op_t = check_expr(ctx, e->as.unary.operand, expected);
                if (op_t->kind != TY_ERROR && !type_is_int(op_t)) {
                    diag_error(ctx->diags, 29, e->span, ctx->source_text, "operator '~' hanya valid untuk integer");
                    t = ctx->res->ty_error;
                } else t = op_t;
            } else if (op == TOK_AMP) {
                Type *op_t = check_expr(ctx, e->as.unary.operand, NULL);
                bool dummy_mut = false;
                if (op_t->kind == TY_ERROR) t = ctx->res->ty_error;
                else if (!is_lvalue(ctx, e->as.unary.operand, &dummy_mut)) {
                    diag_error(ctx->diags, 31, e->span, ctx->source_text, "operator '&' membutuhkan lvalue");
                    t = ctx->res->ty_error;
                } else t = make_ptr_type(ctx, op_t);
            } else if (op == TOK_STAR) {
                Type *op_t = check_expr(ctx, e->as.unary.operand, NULL);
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
                Type *lt = check_expr(ctx, e->as.binary.lhs, ctx->res->ty_bool);
                Type *rt = check_expr(ctx, e->as.binary.rhs, ctx->res->ty_bool);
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
                    rt = check_expr(ctx, e->as.binary.rhs, NULL);
                    lt = check_expr(ctx, e->as.binary.lhs, (type_is_int(rt) || type_is_float(rt)) ? rt : NULL);
                } else {
                    lt = check_expr(ctx, e->as.binary.lhs, NULL);
                    rt = check_expr(ctx, e->as.binary.rhs, lt->kind == TY_NULL ? NULL : lt);
                }
                if (!types_comparable_eq(lt, rt)) {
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
                    rt = check_expr(ctx, e->as.binary.rhs, NULL);
                    lt = check_expr(ctx, e->as.binary.lhs, (type_is_int(rt) || type_is_float(rt)) ? rt : NULL);
                } else {
                    lt = check_expr(ctx, e->as.binary.lhs, NULL);
                    rt = check_expr(ctx, e->as.binary.rhs, (type_is_int(lt) || type_is_float(lt)) ? lt : NULL);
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
                rt = check_expr(ctx, e->as.binary.rhs, NULL);
                lt = check_expr(ctx, e->as.binary.lhs, (type_is_int(rt) || type_is_float(rt)) ? rt : NULL);
            } else {
                lt = check_expr(ctx, e->as.binary.lhs, hint);
                rt = check_expr(ctx, e->as.binary.rhs, (type_is_int(lt) || type_is_float(lt)) ? lt : hint);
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
            Type *dst = resolve_typeref(ctx, e->as.cast.target);
            Type *src = check_expr(ctx, e->as.cast.expr, NULL);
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
            Type *elem_t = check_expr(ctx, e->as.array_lit.elems[0], exp_elem);
            if (exp_elem && elem_t->kind != TY_ERROR && !type_assignable(exp_elem, elem_t)) {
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
                Type *et = check_expr(ctx, e->as.array_lit.elems[i], use_elem);
                if (use_elem->kind != TY_ERROR && et->kind != TY_ERROR && !type_assignable(use_elem, et)) {
                    diag_error(ctx->diags, 21, e->as.array_lit.elems[i]->span, ctx->source_text,
                               "tipe elemen array literal tidak seragam");
                }
            }
            t = (use_elem->kind == TY_ERROR) ? ctx->res->ty_error : make_array_type(ctx, use_elem, total_len);
            break;
        }
        case EXPR_INDEX: {
            Type *obj_t = check_expr(ctx, e->as.index.object, NULL);
            Type *idx_t = check_expr(ctx, e->as.index.index, ctx->res->ty_usize);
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
                int32_t tsym = scope_lookup_local(ctx->global, e->as.field.object->as.ident.name);
                if (tsym >= 0 && ctx->res->symbols[tsym].kind == SYM_TYPE &&
                    ctx->res->symbols[tsym].type->kind == TY_ENUM) {
                    Type *et = ctx->res->symbols[tsym].type;
                    int32_t vidx = find_enum_variant(et, e->as.field.field);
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
            Type *obj_t = check_expr(ctx, e->as.field.object, NULL);
            if (obj_t->kind == TY_ERROR) t = ctx->res->ty_error;
            else if (obj_t->kind == TY_STR) {
                if (str_eq_cstr(e->as.field.field, "ptr"))      t = make_ptr_type(ctx, ctx->res->ty_u8);
                else if (str_eq_cstr(e->as.field.field, "len")) t = ctx->res->ty_usize;
                else {
                    diag_error(ctx->diags, 32, e->span, ctx->source_text,
                               "field '%.*s' tidak ditemukan pada 'str'",
                               (int)e->as.field.field.len, e->as.field.field.data);
                    t = ctx->res->ty_error;
                }
            } else if (obj_t->kind == TY_SLICE || obj_t->kind == TY_ARRAY) {
                if (str_eq_cstr(e->as.field.field, "ptr"))      t = make_ptr_type(ctx, obj_t->elem);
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

static bool eval_const_init(SemaCtx *ctx, Expr *init, Type *expected, Symbol *out_sym) {
    if (!init) return false;
    Type *t = check_expr(ctx, init, expected);
    if (expected && !type_assignable(expected, t)) {
        StrBuf b1, b2;
        strbuf_init(&b1); strbuf_init(&b2);
        diag_error(ctx->diags, 21, init->span, ctx->source_text,
                   "tipe konstanta tidak cocok: mengharapkan '%s', ditemukan '%s'",
                   type_debug_name(expected, &b1), type_debug_name(t, &b2));
        strbuf_destroy(&b1); strbuf_destroy(&b2);
        out_sym->type = expected;
        return false;
    }
    out_sym->type = expected ? expected : t;

    switch (init->kind) {
        case EXPR_INT:
            if (parse_u64_literal(init->as.int_lit.raw, &out_sym->const_u64)) {
                out_sym->const_is_neg = false; out_sym->const_ready = true; return true;
            }
            return false;
        case EXPR_FLOAT:
            if (parse_f64_literal(init->as.float_lit.raw, &out_sym->const_f64)) {
                out_sym->const_ready = true; return true;
            }
            return false;
        case EXPR_UNARY:
            if (init->as.unary.op == TOK_MINUS && init->as.unary.operand->kind == EXPR_INT) {
                if (parse_u64_literal(init->as.unary.operand->as.int_lit.raw, &out_sym->const_u64)) {
                    out_sym->const_is_neg = true; out_sym->const_ready = true; return true;
                }
            } else if (init->as.unary.op == TOK_MINUS && init->as.unary.operand->kind == EXPR_FLOAT) {
                double v = 0.0;
                if (parse_f64_literal(init->as.unary.operand->as.float_lit.raw, &v)) {
                    out_sym->const_f64 = -v; out_sym->const_ready = true; return true;
                }
            }
            break;
        case EXPR_SIZEOF:
            if (init->as.sizeof_expr.resolved_target) {
                out_sym->const_u64 = (uint64_t)init->as.sizeof_expr.resolved_target->size;
                out_sym->const_ready = true; return true;
            }
            return false;
        case EXPR_BOOL:
            out_sym->const_bool = init->as.bool_lit.value; out_sym->const_ready = true; return true;
        case EXPR_STRING:
            out_sym->const_str = init->as.str_lit.value; out_sym->const_ready = true; return true;
        case EXPR_NULL:
            out_sym->const_is_null = true; out_sym->const_ready = true; return true;
        case EXPR_CHAR:
            out_sym->const_u64 = (uint64_t)init->as.char_lit.codepoint; out_sym->const_ready = true; return true;
        default: break;
    }
    diag_error(ctx->diags, 12, init->span, ctx->source_text, "inisialisasi 'const' harus literal konstan");
    return false;
}

static bool check_stmt(SemaCtx *ctx, Stmt *s);

static bool check_block(SemaCtx *ctx, Stmt *blk, bool push_scope) {
    if (!blk || blk->kind != STMT_BLOCK) return false;
    if (push_scope) scope_push(ctx);
    bool guaranteed_ret = false;
    bool warned_unreachable = false;
    for (size_t i = 0; i < blk->as.block.count; i++) {
        Stmt *st = blk->as.block.stmts[i];
        if (guaranteed_ret && !warned_unreachable) {
            diag_warn(ctx->diags, 101, st->span, ctx->source_text,
                      "kode tidak akan pernah dieksekusi (unreachable)");
            warned_unreachable = true;
        }
        if (check_stmt(ctx, st)) guaranteed_ret = true;
    }
    if (push_scope) scope_pop(ctx, true);
    return guaranteed_ret;
}

static bool check_match(SemaCtx *ctx, Stmt *s) {
    Type *scrut_t = check_expr(ctx, s->as.match_stmt.scrutinee, NULL);
    bool has_wildcard = false;
    bool bool_covered[2] = { false, false };
    bool *enum_covered = NULL;
    if (scrut_t->kind == TY_ENUM && scrut_t->variant_count > 0) {
        enum_covered = (bool *)calloc(scrut_t->variant_count, sizeof(bool));
    }

    bool all_arms_return = (s->as.match_stmt.arm_count > 0);
    for (size_t i = 0; i < s->as.match_stmt.arm_count; i++) {
        MatchArm *arm = &s->as.match_stmt.arms[i];
        Pattern *pat = &arm->pattern;
        scope_push(ctx);

        switch (pat->kind) {
            case PAT_WILDCARD:
                has_wildcard = true;
                break;
            case PAT_BOOL:
                if (scrut_t->kind != TY_ERROR && scrut_t->kind != TY_BOOL) {
                    diag_error(ctx->diags, 21, pat->span, ctx->source_text,
                               "pola bool tidak cocok dengan tipe match");
                } else {
                    bool_covered[pat->bool_val ? 1 : 0] = true;
                }
                break;
            case PAT_INT:
                if (scrut_t->kind != TY_ERROR && !type_is_int(scrut_t)) {
                    diag_error(ctx->diags, 21, pat->span, ctx->source_text,
                               "pola integer tidak cocok dengan tipe match");
                } else if (scrut_t->kind != TY_ERROR) {
                    check_int_range(ctx, pat->raw_lit, pat->is_neg, scrut_t, pat->span, NULL);
                }
                break;
            case PAT_CHAR:
                if (scrut_t->kind != TY_ERROR && !type_is_int(scrut_t)) {
                    diag_error(ctx->diags, 21, pat->span, ctx->source_text,
                               "pola char tidak cocok dengan tipe match");
                }
                break;
            case PAT_VARIANT: {
                if (scrut_t->kind != TY_ENUM) {
                    if (scrut_t->kind != TY_ERROR) {
                        diag_error(ctx->diags, 21, pat->span, ctx->source_text,
                                   "pola varian hanya valid pada tipe enum/Option/Result");
                    }
                    break;
                }
                if (pat->enum_name.len > 0 && !str_eq(pat->enum_name, scrut_t->name)) {
                    diag_error(ctx->diags, 21, pat->span, ctx->source_text,
                               "nama enum pada pola tidak cocok dengan scrutinee");
                    break;
                }
                int32_t vidx = find_enum_variant(scrut_t, pat->variant_name);
                if (vidx < 0) {
                    diag_error(ctx->diags, 20, pat->span, ctx->source_text,
                               "varian '%.*s' tidak ditemukan pada enum '%.*s'",
                               (int)pat->variant_name.len, pat->variant_name.data,
                               (int)scrut_t->name.len, scrut_t->name.data);
                    break;
                }
                pat->variant_index = vidx;
                if (enum_covered) enum_covered[vidx] = true;
                const EnumVariant *ev = &scrut_t->variants[vidx];
                if (pat->binding_count != ev->payload_count) {
                    diag_error(ctx->diags, 24, pat->span, ctx->source_text,
                               "jumlah binding varian '%.*s' tidak cocok: mengharapkan %u, ditemukan %zu",
                               (int)ev->name.len, ev->name.data, ev->payload_count, pat->binding_count);
                }
                size_t bn = pat->binding_count < ev->payload_count ? pat->binding_count : ev->payload_count;
                for (size_t b = 0; b < bn; b++) {
                    Symbol bs;
                    memset(&bs, 0, sizeof(bs));
                    bs.kind = SYM_VAR;
                    bs.name = pat->bindings[b].name;
                    bs.span = pat->bindings[b].span;
                    bs.type = ev->payload_types[b];
                    bs.is_mut = false;
                    bs.is_used = true; /* suppress unused noise if arm just matches tag */
                    bs.owner_fn_id = ctx->cur_fn_id;
                    int32_t bid = add_symbol(ctx, bs);
                    if (bid >= 0) {
                        scope_bind(ctx, ctx->scope, bs.name, bid, bs.span);
                        pat->bindings[b].sym_id = bid;
                    }
                }
                break;
            }
        }

        bool arm_ret = false;
        if (arm->body) arm_ret = check_block(ctx, arm->body, false);
        else if (arm->expr) check_expr(ctx, arm->expr, NULL);
        if (!arm_ret) all_arms_return = false;
        scope_pop(ctx, true);
    }

    bool exhaustive = has_wildcard;
    if (!exhaustive && scrut_t->kind == TY_ERROR) exhaustive = true;
    if (!exhaustive && scrut_t->kind == TY_BOOL) exhaustive = bool_covered[0] && bool_covered[1];
    if (!exhaustive && scrut_t->kind == TY_ENUM && enum_covered) {
        exhaustive = true;
        for (uint32_t v = 0; v < scrut_t->variant_count; v++) {
            if (!enum_covered[v]) { exhaustive = false; break; }
        }
    }
    free(enum_covered);

    if (!exhaustive) {
        diag_error(ctx->diags, 33, s->span, ctx->source_text,
                   "pernyataan 'match' tidak menyeluruh (non-exhaustive); tambahkan lengan yang hilang atau '_'");
    }
    return exhaustive && all_arms_return;
}

static bool check_stmt(SemaCtx *ctx, Stmt *s) {
    if (!s) return false;
    switch (s->kind) {
        case STMT_BLOCK:
            return check_block(ctx, s, true);
        case STMT_LET: {
            Type *ann = s->as.let_decl.type_ann ? resolve_typeref(ctx, s->as.let_decl.type_ann) : NULL;
            Type *init_t = check_expr(ctx, s->as.let_decl.init, ann);
            if (ann && !type_assignable(ann, init_t)) {
                StrBuf b1, b2;
                strbuf_init(&b1); strbuf_init(&b2);
                diag_error(ctx->diags, 21, s->as.let_decl.init->span, ctx->source_text,
                           "tipe inisialisasi tidak cocok: mengharapkan '%s', ditemukan '%s'",
                           type_debug_name(ann, &b1), type_debug_name(init_t, &b2));
                strbuf_destroy(&b1); strbuf_destroy(&b2);
            }
            Type *final_t = ann ? ann : init_t;
            if (final_t->kind == TY_VOID) {
                diag_error(ctx->diags, 21, s->span, ctx->source_text, "variabel tidak boleh bertipe 'void'");
                final_t = ctx->res->ty_error;
            }
            if (final_t->kind == TY_NULL) {
                diag_error(ctx->diags, 21, s->span, ctx->source_text,
                           "tambahkan anotasi tipe pointer (mis. ': ptr') untuk inisialisasi 'null'");
                final_t = ctx->res->ty_error;
            }
            Symbol sym;
            memset(&sym, 0, sizeof(sym));
            sym.kind = SYM_VAR;
            sym.name = s->as.let_decl.name;
            sym.span = s->span;
            sym.type = final_t;
            sym.is_mut = s->as.let_decl.is_mut;
            sym.owner_fn_id = ctx->cur_fn_id;
            int32_t id = add_symbol(ctx, sym);
            if (id >= 0) {
                scope_bind(ctx, ctx->scope, sym.name, id, s->span);
                s->as.let_decl.sym_id = id;
            }
            return false;
        }
        case STMT_CONST: {
            Type *ann = s->as.const_decl.type_ann ? resolve_typeref(ctx, s->as.const_decl.type_ann) : NULL;
            Symbol sym;
            memset(&sym, 0, sizeof(sym));
            sym.kind = SYM_CONST;
            sym.name = s->as.const_decl.name;
            sym.span = s->span;
            sym.owner_fn_id = ctx->cur_fn_id;
            eval_const_init(ctx, s->as.const_decl.init, ann, &sym);
            int32_t id = add_symbol(ctx, sym);
            if (id >= 0) {
                scope_bind(ctx, ctx->scope, sym.name, id, s->span);
                s->as.const_decl.sym_id = id;
            }
            return false;
        }
        case STMT_DEFER:
            if (s->as.defer_stmt.body) {
                if (s->as.defer_stmt.body->kind == STMT_BLOCK) {
                    check_block(ctx, s->as.defer_stmt.body, true);
                } else {
                    check_stmt(ctx, s->as.defer_stmt.body);
                }
            }
            return false;
        case STMT_ASM:
            return false;
        case STMT_RETURN:
            if (!s->as.ret.value) {
                if (ctx->cur_ret_type->kind != TY_VOID && ctx->cur_ret_type->kind != TY_ERROR) {
                    diag_error(ctx->diags, 21, s->span, ctx->source_text,
                               "fungsi bertipe '%s' wajib mengembalikan nilai",
                               type_debug_name(ctx->cur_ret_type, NULL));
                }
            } else if (ctx->cur_ret_type->kind == TY_VOID) {
                diag_error(ctx->diags, 21, s->span, ctx->source_text, "fungsi 'void' tidak boleh mengembalikan nilai");
                check_expr(ctx, s->as.ret.value, NULL);
            } else {
                Type *vt = check_expr(ctx, s->as.ret.value, ctx->cur_ret_type);
                if (!type_assignable(ctx->cur_ret_type, vt)) {
                    StrBuf b1, b2;
                    strbuf_init(&b1); strbuf_init(&b2);
                    diag_error(ctx->diags, 21, s->as.ret.value->span, ctx->source_text,
                               "tipe nilai return tidak cocok: mengharapkan '%s', ditemukan '%s'",
                               type_debug_name(ctx->cur_ret_type, &b1), type_debug_name(vt, &b2));
                    strbuf_destroy(&b1); strbuf_destroy(&b2);
                }
            }
            return true;
        case STMT_IF: {
            Type *ct = check_expr(ctx, s->as.if_stmt.cond, ctx->res->ty_bool);
            if (ct->kind != TY_ERROR && ct->kind != TY_BOOL) {
                diag_error(ctx->diags, 21, s->as.if_stmt.cond->span, ctx->source_text, "kondisi 'if' harus 'bool'");
            }
            bool then_ret = check_block(ctx, s->as.if_stmt.then_blk, true);
            bool else_ret = false;
            if (s->as.if_stmt.else_blk) {
                else_ret = (s->as.if_stmt.else_blk->kind == STMT_IF)
                    ? check_stmt(ctx, s->as.if_stmt.else_blk)
                    : check_block(ctx, s->as.if_stmt.else_blk, true);
            }
            return then_ret && else_ret;
        }
        case STMT_MATCH:
            return check_match(ctx, s);
        case STMT_WHILE: {
            Type *ct = check_expr(ctx, s->as.while_stmt.cond, ctx->res->ty_bool);
            if (ct->kind != TY_ERROR && ct->kind != TY_BOOL) {
                diag_error(ctx->diags, 21, s->as.while_stmt.cond->span, ctx->source_text, "kondisi 'while' harus 'bool'");
            }
            ctx->loop_depth++;
            check_block(ctx, s->as.while_stmt.body, true);
            ctx->loop_depth--;
            return false;
        }
        case STMT_FOR: {
            Type *var_t = ctx->res->ty_i64;
            if (s->as.for_stmt.is_range) {
                Type *st = check_expr(ctx, s->as.for_stmt.start, NULL);
                Type *et = check_expr(ctx, s->as.for_stmt.end, type_is_int(st) ? st : NULL);
                if (st->kind != TY_ERROR && !type_is_int(st)) {
                    diag_error(ctx->diags, 21, s->as.for_stmt.start->span, ctx->source_text,
                               "batas awal range 'for' harus integer");
                } else if (et->kind != TY_ERROR && !type_eq(st, et)) {
                    diag_error(ctx->diags, 21, s->as.for_stmt.end->span, ctx->source_text,
                               "batas awal dan akhir range 'for' harus bertipe sama");
                } else {
                    var_t = st;
                }
            } else {
                Type *it = check_expr(ctx, s->as.for_stmt.start, NULL);
                if (it->kind == TY_ARRAY || it->kind == TY_SLICE) {
                    var_t = it->elem;
                } else if (it->kind != TY_ERROR) {
                    diag_error(ctx->diags, 29, s->as.for_stmt.start->span, ctx->source_text,
                               "loop 'for' hanya mendukung range (a..b) atau array/slice");
                    var_t = ctx->res->ty_error;
                }
            }
            scope_push(ctx);
            Symbol vs;
            memset(&vs, 0, sizeof(vs));
            vs.kind = SYM_VAR;
            vs.name = s->as.for_stmt.var_name;
            vs.span = s->as.for_stmt.var_span;
            vs.type = var_t;
            vs.is_mut = false;
            vs.is_used = true;
            vs.owner_fn_id = ctx->cur_fn_id;
            int32_t vid = add_symbol(ctx, vs);
            if (vid >= 0) {
                scope_bind(ctx, ctx->scope, vs.name, vid, vs.span);
                s->as.for_stmt.var_sym_id = vid;
            }
            ctx->loop_depth++;
            check_block(ctx, s->as.for_stmt.body, false);
            ctx->loop_depth--;
            scope_pop(ctx, true);
            return false;
        }
        case STMT_BREAK:
        case STMT_CONTINUE:
            if (ctx->loop_depth == 0) {
                diag_error(ctx->diags, 26, s->span, ctx->source_text,
                           "'break'/'continue' hanya boleh berada di dalam loop");
            }
            return true;
        case STMT_ASSIGN: {
            /* Detect UI control property mutation: Window.widget_id.prop = expr */
            if (s->as.assign.target && s->as.assign.target->kind == EXPR_FIELD &&
                s->as.assign.target->as.field.object &&
                s->as.assign.target->as.field.object->kind == EXPR_FIELD &&
                s->as.assign.target->as.field.object->as.field.object &&
                s->as.assign.target->as.field.object->as.field.object->kind == EXPR_IDENT) {
                StrView win_name = s->as.assign.target->as.field.object->as.field.object->as.ident.name;
                StrView wid_name = s->as.assign.target->as.field.object->as.field.field;
                StrView prop_name = s->as.assign.target->as.field.field;
                if (ctx->ui_doc) {
                    const CziNode *wn = czi_find_widget(ctx->ui_doc, win_name, wid_name);
                    if (wn) {
                        if (s->as.assign.op != TOK_ASSIGN) {
                            diag_error(ctx->diags, 43, s->span, ctx->source_text,
                                       "properti UI hanya mendukung assignment '='");
                        }
                        bool is_text = str_eq_cstr(prop_name, "text");
                        bool is_val  = str_eq_cstr(prop_name, "value");
                        if (!is_text && !is_val) {
                            diag_error(ctx->diags, 43, s->span, ctx->source_text,
                                       "properti UI '%.*s' tidak dikenal (gunakan 'text' atau 'value')",
                                       (int)prop_name.len, prop_name.data);
                        }
                        if (is_val) {
                            Type *rt = check_expr(ctx, s->as.assign.value, ctx->res->ty_i64);
                            if (rt->kind != TY_ERROR && !type_is_int(rt) && rt->kind != TY_BOOL) {
                                diag_error(ctx->diags, 43, s->as.assign.value->span, ctx->source_text,
                                           "properti '.value' membutuhkan nilai integer atau bool");
                            }
                            s->as.assign.ui_widget_id = wn->widget_id;
                            s->as.assign.ui_is_value = true;
                            return false;
                        }
                        Type *rt = check_expr(ctx, s->as.assign.value, ctx->res->ty_str);
                        if (rt->kind != TY_ERROR && rt->kind != TY_STR) {
                            diag_error(ctx->diags, 43, s->as.assign.value->span, ctx->source_text,
                                       "properti '.text' membutuhkan nilai bertipe 'str'");
                        }
                        s->as.assign.ui_widget_id = wn->widget_id;
                        s->as.assign.ui_is_value = false;
                        return false;
                    }
                    /* If left side matches a known window name, report CZ042 clearly. */
                    for (size_t wi = 0; wi < ctx->ui_doc->decl_count; wi++) {
                        if (str_eq(ctx->ui_doc->decls[wi]->name, win_name)) {
                            diag_error(ctx->diags, 42, s->as.assign.target->span, ctx->source_text,
                                       "kontrol '%.*s' tidak ditemukan pada window '%.*s'",
                                       (int)wid_name.len, wid_name.data, (int)win_name.len, win_name.data);
                            return false;
                        }
                    }
                }
            }

            Type *lt = check_expr(ctx, s->as.assign.target, NULL);
            bool is_mut = false;
            if (lt->kind != TY_ERROR) {
                if (!is_lvalue(ctx, s->as.assign.target, &is_mut)) {
                    diag_error(ctx->diags, 31, s->as.assign.target->span, ctx->source_text,
                               "target assignment bukan lvalue yang valid");
                } else if (!is_mut) {
                    diag_error(ctx->diags, 23, s->as.assign.target->span, ctx->source_text,
                               "tidak dapat memodifikasi variabel immutable ('let'/'const')");
                }
            }
            Type *rt = check_expr(ctx, s->as.assign.value, lt);
            if (s->as.assign.op == TOK_ASSIGN) {
                if (!type_assignable(lt, rt)) {
                    StrBuf b1, b2;
                    strbuf_init(&b1); strbuf_init(&b2);
                    diag_error(ctx->diags, 21, s->as.assign.value->span, ctx->source_text,
                               "tipe assignment tidak cocok: mengharapkan '%s', ditemukan '%s'",
                               type_debug_name(lt, &b1), type_debug_name(rt, &b2));
                    strbuf_destroy(&b1); strbuf_destroy(&b2);
                }
            } else if (lt->kind != TY_ERROR && rt->kind != TY_ERROR) {
                bool ok_float = type_is_float(lt) && type_eq(lt, rt) &&
                                (s->as.assign.op == TOK_PLUS_EQ || s->as.assign.op == TOK_MINUS_EQ ||
                                 s->as.assign.op == TOK_STAR_EQ || s->as.assign.op == TOK_SLASH_EQ);
                bool ok_int = type_is_int(lt) && type_eq(lt, rt);
                if (!ok_int && !ok_float) {
                    diag_error(ctx->diags, 29, s->span, ctx->source_text,
                               "operator compound assignment tidak valid untuk tipe operand ini");
                }
            }
            return false;
        }
        case STMT_EXPR:
            check_expr(ctx, s->as.expr_stmt.expr, NULL);
            return false;
    }
    return false;
}

bool sema_analyze_with_ui(Program *program, const CziDoc *ui_doc, StrView source_text, DiagList *diags, SemaResult *out) {
    const char *tarch = out->target_arch;
    memset(out, 0, sizeof(*out));
    out->target_arch = tarch;
    out->arena = program->arena;
    out->main_sym_id = -1;
    uint32_t psz = (tarch && (strcmp(tarch, "wasm32") == 0 || strcmp(tarch, "x86") == 0)) ? 4u : 8u;

    out->ty_error = make_type(program->arena, TY_ERROR, 0, 1, false, NULL);
    out->ty_void  = make_type(program->arena, TY_VOID,  0, 1, false, NULL);
    out->ty_bool  = make_type(program->arena, TY_BOOL,  1, 1, false, NULL);
    out->ty_i8    = make_type(program->arena, TY_I8,    1, 1, true,  NULL);
    out->ty_u8    = make_type(program->arena, TY_U8,    1, 1, false, NULL);
    out->ty_i16   = make_type(program->arena, TY_I16,   2, 2, true,  NULL);
    out->ty_u16   = make_type(program->arena, TY_U16,   2, 2, false, NULL);
    out->ty_i32   = make_type(program->arena, TY_I32,   4, 4, true,  NULL);
    out->ty_u32   = make_type(program->arena, TY_U32,   4, 4, false, NULL);
    out->ty_i64   = make_type(program->arena, TY_I64,   8, 8, true,  NULL);
    out->ty_u64   = make_type(program->arena, TY_U64,   8, 8, false, NULL);
    out->ty_isize = make_type(program->arena, TY_ISIZE, psz, psz, true,  NULL);
    out->ty_usize = make_type(program->arena, TY_USIZE, psz, psz, false, NULL);
    out->ty_f32   = make_type(program->arena, TY_F32,   4, 4, true,  NULL);
    out->ty_f64   = make_type(program->arena, TY_F64,   8, 8, true,  NULL);
    out->ty_str   = make_type(program->arena, TY_STR,   psz * 2u, psz, false, NULL);
    out->ty_ptr   = make_type(program->arena, TY_PTR,   psz, psz, false, NULL);
    out->ty_null  = make_type(program->arena, TY_NULL,  psz, psz, false, NULL);

    SemaCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.res = out;
    ctx.program = program;
    ctx.ui_doc = ui_doc;
    ctx.source_text = source_text;
    ctx.diags = diags;
    ctx.cur_fn_id = -1;

    size_t initial_errors = diags ? diags->error_count : 0;
    if (!lower_v2_program(program, source_text, diags)) {
        /* Continue collecting errors cleanly only if needed; bail if fatal trait mismatch occurred */
    }
    Scope *global = scope_push(&ctx);
    ctx.global = global;

    /* Pass 1a: register struct & enum type names. */
    for (size_t i = 0; i < program->decl_count; i++) {
        Decl *d = program->decls[i];
        if (d->kind != DECL_STRUCT && d->kind != DECL_ENUM) continue;
        Type *ut = (Type *)arena_alloc_zero(program->arena, sizeof(Type), 8u);
        ut->kind = (d->kind == DECL_STRUCT) ? TY_STRUCT : TY_ENUM;
        ut->name = d->name;
        ut->is_packed = (d->kind == DECL_STRUCT) && d->as.struct_decl.is_packed;
        ut->layout_state = 0u;

        Symbol sym;
        memset(&sym, 0, sizeof(sym));
        sym.kind = SYM_TYPE;
        sym.name = d->name;
        sym.span = d->span;
        sym.type = ut;
        sym.owner_fn_id = -1;
        int32_t id = add_symbol(&ctx, sym);
        if (id >= 0 && scope_bind(&ctx, global, sym.name, id, d->span)) {
            d->sym_id = id;
        }
    }

    /* Pass 1b: compute exact struct & enum layouts. */
    for (size_t i = 0; i < program->decl_count; i++) {
        Decl *d = program->decls[i];
        if (d->sym_id < 0) continue;
        if (d->kind == DECL_STRUCT) finalize_struct_layout(&ctx, d, out->symbols[d->sym_id].type);
        else if (d->kind == DECL_ENUM) finalize_enum_layout(&ctx, d, out->symbols[d->sym_id].type);
    }

    /* Pass 1c: register top-level const, state, extern fn, and fn signatures. */
    for (size_t i = 0; i < program->decl_count; i++) {
        Decl *d = program->decls[i];
        if (d->kind == DECL_STRUCT || d->kind == DECL_ENUM || d->kind == DECL_USE ||
            d->kind == DECL_EVENT || d->kind == DECL_TRAIT || d->kind == DECL_IMPL) continue;

        Symbol sym;
        memset(&sym, 0, sizeof(sym));
        sym.name = d->name;
        sym.span = d->span;
        sym.owner_fn_id = -1;

        if (d->kind == DECL_STATE) {
            sym.kind = SYM_STATE;
            sym.is_mut = true;
            Type *ann = d->as.state_decl.type_ann ? resolve_typeref(&ctx, d->as.state_decl.type_ann) : NULL;
            eval_const_init(&ctx, d->as.state_decl.init, ann, &sym);
            int32_t id = add_symbol(&ctx, sym);
            if (id >= 0) { scope_bind(&ctx, global, sym.name, id, d->span); d->sym_id = id; }
        } else if (d->kind == DECL_CONST) {
            sym.kind = SYM_CONST;
            Type *ann = d->as.const_decl.type_ann ? resolve_typeref(&ctx, d->as.const_decl.type_ann) : NULL;
            eval_const_init(&ctx, d->as.const_decl.init, ann, &sym);
            int32_t existing = scope_lookup_local(global, sym.name);
            if (existing >= 0 && out->symbols[existing].kind == SYM_EXTERN_FN &&
                str_eq(out->symbols[existing].lib_name, sym.lib_name)) {
                /* Allow identical extern declarations shared across imported std/user modules. */
                d->sym_id = existing;
            } else {
                int32_t id = add_symbol(&ctx, sym);
                if (id >= 0) { scope_bind(&ctx, global, sym.name, id, d->span); d->sym_id = id; }
            }
        } else if (d->kind == DECL_EXTERN_FN) {
            if (d->as.extern_fn.lib_name.len == 0 || d->name.len == 0) {
                diag_error(diags, 53, d->span, source_text,
                           "deklarasi 'extern' membutuhkan nama library dan nama simbol");
            }
            sym.kind = SYM_EXTERN_FN;
            sym.lib_name = d->as.extern_fn.lib_name;
            sym.type = resolve_typeref(&ctx, d->as.extern_fn.ret_type);
            sym.param_count = d->as.extern_fn.param_count;
            if (sym.param_count > 0) {
                sym.param_types = (Type **)arena_alloc(program->arena, sym.param_count * sizeof(Type *), 8u);
                sym.param_names = (StrView *)arena_alloc(program->arena, sym.param_count * sizeof(StrView), 8u);
                for (size_t p = 0; p < sym.param_count; p++) {
                    sym.param_types[p] = resolve_typeref(&ctx, d->as.extern_fn.params[p].type_ann);
                    sym.param_names[p] = d->as.extern_fn.params[p].name;
                }
            }
            int32_t existing = scope_lookup_local(global, sym.name);
            if (existing >= 0 && out->symbols[existing].kind == SYM_EXTERN_FN &&
                str_eq(out->symbols[existing].lib_name, sym.lib_name)) {
                /* Allow identical extern declarations shared across imported std/user modules. */
                d->sym_id = existing;
            } else {
                int32_t id = add_symbol(&ctx, sym);
                if (id >= 0) { scope_bind(&ctx, global, sym.name, id, d->span); d->sym_id = id; }
            }
        } else if (d->kind == DECL_FN) {
            sym.kind = SYM_FN;
            sym.type = resolve_typeref(&ctx, d->as.fn_decl.ret_type);
            sym.param_count = d->as.fn_decl.param_count;
            if (sym.param_count > 0) {
                sym.param_types = (Type **)arena_alloc(program->arena, sym.param_count * sizeof(Type *), 8u);
                sym.param_names = (StrView *)arena_alloc(program->arena, sym.param_count * sizeof(StrView), 8u);
                for (size_t p = 0; p < sym.param_count; p++) {
                    sym.param_types[p] = resolve_typeref(&ctx, d->as.fn_decl.params[p].type_ann);
                    sym.param_names[p] = d->as.fn_decl.params[p].name;
                }
            }
            int32_t id = add_symbol(&ctx, sym);
            if (id >= 0 && scope_bind(&ctx, global, sym.name, id, d->span)) {
                d->sym_id = id;
                if (str_eq_cstr(d->name, "main")) {
                    if (sym.param_count != 0 ||
                        (sym.type->kind != TY_VOID && sym.type->kind != TY_I32 &&
                         sym.type->kind != TY_U32 && sym.type->kind != TY_I64)) {
                        diag_error(diags, 34, d->span, source_text,
                                   "fn main() tidak boleh memiliki parameter dan harus mengembalikan void/i32/u32/i64");
                    } else {
                        out->main_sym_id = id;
                    }
                }
            }
        }
    }

    /* Pass 2: type-check function bodies. */
    for (size_t i = 0; i < program->decl_count; i++) {
        Decl *d = program->decls[i];
        if (d->kind != DECL_FN || d->sym_id < 0) continue;

        Symbol *fn_sym = &out->symbols[d->sym_id];
        ctx.cur_fn_id = d->sym_id;
        ctx.cur_ret_type = fn_sym->type;
        ctx.loop_depth = 0;

        scope_push(&ctx);
        for (size_t p = 0; p < d->as.fn_decl.param_count; p++) {
            Param *param = &d->as.fn_decl.params[p];
            Symbol ps;
            memset(&ps, 0, sizeof(ps));
            ps.kind = SYM_PARAM;
            ps.name = param->name;
            ps.span = param->span;
            /* Re-index out->symbols every iteration because add_symbol() may realloc! */
            ps.type = out->symbols[d->sym_id].param_types[p];
            ps.is_mut = false;
            ps.owner_fn_id = d->sym_id;
            int32_t pid = add_symbol(&ctx, ps);
            if (pid >= 0) {
                scope_bind(&ctx, ctx.scope, ps.name, pid, param->span);
                param->sym_id = pid;
            }
        }

        bool returns = check_block(&ctx, d->as.fn_decl.body, false);
        if (!returns && ctx.cur_ret_type->kind != TY_VOID && ctx.cur_ret_type->kind != TY_ERROR) {
            diag_error(diags, 25, d->span, source_text,
                       "fungsi '%.*s' tidak mengembalikan nilai di semua jalur eksekusi",
                       (int)d->name.len, d->name.data);
        }
        scope_pop(&ctx, true);
    }

    /* Pass 2b: validate and type-check `on Window[.id].event` handlers. */
    for (size_t i = 0; i < program->decl_count; i++) {
        Decl *d = program->decls[i];
        if (d->kind != DECL_EVENT) continue;
        if (!ui_doc) {
            diag_error(diags, 40, d->span, source_text,
                       "handler 'on' membutuhkan deklarasi 'use ui \"...czi\"'");
            continue;
        }
        bool found_win = false;
        for (size_t wi = 0; wi < ui_doc->decl_count; wi++) {
            if (!ui_doc->decls[wi]->is_component &&
                str_eq(ui_doc->decls[wi]->name, d->as.event_decl.window_name)) {
                found_win = true;
                break;
            }
        }
        if (!found_win) {
            diag_error(diags, 42, d->span, source_text,
                       "window '%.*s' tidak ditemukan pada file *.czi",
                       (int)d->as.event_decl.window_name.len, d->as.event_decl.window_name.data);
        } else if (d->as.event_decl.widget_id.len == 0) {
            if (str_eq_cstr(d->as.event_decl.event_name, "load")) {
                d->as.event_decl.resolved_widget_id = -1;
            } else if (str_eq_cstr(d->as.event_decl.event_name, "timer")) {
                d->as.event_decl.resolved_widget_id = -2;
            } else {
                diag_error(diags, 42, d->span, source_text,
                           "event window '%.*s' tidak dikenal (gunakan 'load' atau 'timer')",
                           (int)d->as.event_decl.event_name.len, d->as.event_decl.event_name.data);
            }
        } else {
            const CziNode *wn = czi_find_widget(ui_doc, d->as.event_decl.window_name, d->as.event_decl.widget_id);
            if (!wn) {
                diag_error(diags, 42, d->span, source_text,
                           "kontrol '%.*s' tidak ditemukan pada window '%.*s'",
                           (int)d->as.event_decl.widget_id.len, d->as.event_decl.widget_id.data,
                           (int)d->as.event_decl.window_name.len, d->as.event_decl.window_name.data);
            } else if (!str_eq_cstr(d->as.event_decl.event_name, "click") &&
                       !str_eq_cstr(d->as.event_decl.event_name, "change")) {
                diag_error(diags, 42, d->span, source_text,
                           "event kontrol '%.*s' tidak dikenal (gunakan 'click' atau 'change')",
                           (int)d->as.event_decl.event_name.len, d->as.event_decl.event_name.data);
            } else {
                d->as.event_decl.resolved_widget_id = wn->widget_id;
            }
        }

        ctx.cur_fn_id = -1;
        ctx.cur_ret_type = out->ty_void;
        ctx.loop_depth = 0;
        check_block(&ctx, d->as.event_decl.body, true);
    }

    /* Emit optional warn[CZ104] for buttons lacking an `on` click handler (design-first). */
    if (ui_doc && diags) {
        for (size_t wi = 0; wi < ui_doc->widget_count; wi++) {
            const CziNode *wn = ui_doc->widgets_by_id[wi];
            if (!str_eq_cstr(wn->kind, "button")) continue;
            bool bound = false;
            for (size_t i = 0; i < program->decl_count; i++) {
                const Decl *d = program->decls[i];
                if (d->kind == DECL_EVENT && d->as.event_decl.resolved_widget_id == wn->widget_id) {
                    bound = true;
                    break;
                }
            }
            if (!bound) {
                diag_warn(diags, 104, wn->span, ui_doc->source_text,
                          "kontrol button '%.*s' belum memiliki handler 'on' (no-op default)",
                          (int)wn->id.len, wn->id.data);
            }
        }
    }

    scope_pop(&ctx, false);
    return !diags || diags->error_count == initial_errors;
}

bool sema_analyze(Program *program, StrView source_text, DiagList *diags, SemaResult *out) {
    return sema_analyze_with_ui(program, NULL, source_text, diags, out);
}

void sema_result_destroy(SemaResult *res) {
    if (!res) return;
    free(res->symbols);
    free(res->generic_cache);
    memset(res, 0, sizeof(*res));
}
