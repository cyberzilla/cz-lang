#ifndef CZ_FRONTEND_SEMA_H
#define CZ_FRONTEND_SEMA_H

#include "../common/arena.h"
#include "../common/diag.h"
#include "../common/str.h"
#include "ast.h"
#include "czi_parser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum TypeKind {
    TY_ERROR = 0,
    TY_VOID,
    TY_BOOL,
    TY_I8,
    TY_U8,
    TY_I16,
    TY_U16,
    TY_I32,
    TY_U32,
    TY_I64,
    TY_U64,
    TY_ISIZE,
    TY_USIZE,
    TY_F32,
    TY_F64,
    TY_STR,
    TY_PTR,
    TY_TYPED_PTR,
    TY_ARRAY,
    TY_SLICE,
    TY_STRUCT,
    TY_ENUM,
    TY_NULL
} TypeKind;

typedef struct StructField {
    StrView name;
    Type *type;
    uint32_t offset;
} StructField;

typedef struct EnumVariant {
    StrView name;
    uint32_t tag;
    Type **payload_types;
    uint32_t *payload_offsets; /* byte offsets from enum start (already includes payload_offset) */
    uint32_t payload_count;
} EnumVariant;

struct Type {
    TypeKind kind;
    uint32_t size;
    uint32_t align;
    bool is_signed;
    Type *elem;            /* TY_TYPED_PTR, TY_ARRAY, TY_SLICE */
    uint32_t array_len;    /* TY_ARRAY */
    StrView name;          /* TY_STRUCT, TY_ENUM */
    StructField *fields;   /* TY_STRUCT */
    uint32_t field_count;  /* TY_STRUCT */
    bool is_packed;        /* TY_STRUCT */
    EnumVariant *variants; /* TY_ENUM */
    uint32_t variant_count;/* TY_ENUM */
    uint32_t payload_off;  /* TY_ENUM (offset after u32 tag) */
    uint8_t enum_builtin;  /* 0=user, 1=Option<T>, 2=Result<T,E> */
    Type *type_arg0;       /* Option T / Result T */
    Type *type_arg1;       /* Result E */
    uint8_t layout_state;  /* 0=unresolved, 1=resolving, 2=done */
};

typedef enum SymbolKind {
    SYM_CONST = 0,
    SYM_VAR,
    SYM_PARAM,
    SYM_FN,
    SYM_EXTERN_FN,
    SYM_TYPE,
    SYM_STATE
} SymbolKind;

typedef struct Symbol {
    int32_t id;
    SymbolKind kind;
    StrView name;
    SourceSpan span;
    Type *type;        /* For functions, this is the return type. */
    bool is_mut;
    bool is_used;
    bool const_ready;
    bool const_is_neg;
    uint64_t const_u64;
    double const_f64;
    bool const_bool;
    bool const_is_null;
    StrView const_str;
    StrView lib_name;  /* SYM_EXTERN_FN */
    Type **param_types;
    StrView *param_names;
    size_t param_count;
    int32_t owner_fn_id;
} Symbol;

typedef struct SemaResult {
    Arena *arena;
    Symbol *symbols;
    size_t symbol_count;
    size_t symbol_cap;

    Type **generic_cache;
    size_t generic_count;
    size_t generic_cap;

    Type *ty_error;
    Type *ty_void;
    Type *ty_bool;
    Type *ty_i8;
    Type *ty_u8;
    Type *ty_i16;
    Type *ty_u16;
    Type *ty_i32;
    Type *ty_u32;
    Type *ty_i64;
    Type *ty_u64;
    Type *ty_isize;
    Type *ty_usize;
    Type *ty_f32;
    Type *ty_f64;
    Type *ty_str;
    Type *ty_ptr;
    Type *ty_null;

    int32_t main_sym_id; /* -1 if no fn main */
    const char *target_arch; /* optional target arch override (e.g. "wasm32" for 4B ptr/usize) */
} SemaResult;

bool sema_analyze_with_ui(Program *program, const CziDoc *ui_doc, StrView source_text, DiagList *diags, SemaResult *out);
bool sema_analyze(Program *program, StrView source_text, DiagList *diags, SemaResult *out);
void sema_result_destroy(SemaResult *res);

bool type_is_int(const Type *t);
bool type_is_float(const Type *t);
bool type_is_ptr(const Type *t);
bool type_is_aggregate(const Type *t);
bool type_needs_indirect_abi(const Type *t);
bool type_eq(const Type *a, const Type *b);
const char *type_debug_name(const Type *t, StrBuf *scratch);

#endif /* CZ_FRONTEND_SEMA_H */
