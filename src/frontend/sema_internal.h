#ifndef CZ_FRONTEND_SEMA_INTERNAL_H
#define CZ_FRONTEND_SEMA_INTERNAL_H

#include "sema.h"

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

/* Shared helpers implemented in sema.c */
Type *sema_make_ptr_type(SemaCtx *ctx, Type *elem);
Type *sema_make_slice_type(SemaCtx *ctx, Type *elem);
Type *sema_make_array_type(SemaCtx *ctx, Type *elem, uint32_t len);
Type *sema_get_option_type(SemaCtx *ctx, Type *elem);
Type *sema_get_result_type(SemaCtx *ctx, Type *ok_ty, Type *err_ty);
bool sema_type_assignable(const Type *dst, const Type *src);
bool sema_types_comparable_eq(const Type *a, const Type *b);
int32_t sema_scope_lookup_local(const Scope *s, StrView name);
int32_t sema_scope_lookup(const SemaCtx *ctx, StrView name);
void sema_ensure_type_layout(SemaCtx *ctx, Type *t);
int32_t sema_find_enum_variant(const Type *et, StrView name);
Type *sema_resolve_typeref(SemaCtx *ctx, const TypeRef *tr);

/* Expression & literal checking implemented in sema_expr.c */
bool sema_parse_u64_literal(StrView raw, uint64_t *out_val);
bool sema_parse_f64_literal(StrView raw, double *out_val);
bool sema_check_int_range(SemaCtx *ctx, StrView raw, bool is_neg, Type *target, SourceSpan span, uint64_t *out_mag);
bool sema_is_lvalue(const SemaCtx *ctx, const Expr *e, bool *out_mutable);
bool sema_check_or_block(SemaCtx *ctx, Stmt *blk, Type *expected_ty, SourceSpan sp);
Type *sema_check_expr(SemaCtx *ctx, Expr *e, Type *expected);

#endif /* CZ_FRONTEND_SEMA_INTERNAL_H */
