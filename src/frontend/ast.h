#ifndef CZ_FRONTEND_AST_H
#define CZ_FRONTEND_AST_H

#include "../common/diag.h"
#include "../common/str.h"
#include "lexer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct Type Type; /* Owned and defined by sema.h */

typedef enum TypeRefKind {
    TYPEREF_NAME = 0,
    TYPEREF_PTR,
    TYPEREF_ARRAY,
    TYPEREF_SLICE,
    TYPEREF_OPTIONAL,
    TYPEREF_GENERIC
} TypeRefKind;

typedef struct TypeRef TypeRef;

struct TypeRef {
    TypeRefKind kind;
    SourceSpan span;
    StrView name;         /* TYPEREF_NAME, TYPEREF_GENERIC */
    TypeRef *elem;        /* TYPEREF_PTR, TYPEREF_ARRAY, TYPEREF_SLICE, TYPEREF_OPTIONAL */
    uint64_t array_len;   /* TYPEREF_ARRAY */
    TypeRef **type_args;  /* TYPEREF_GENERIC */
    size_t type_arg_count;
};

typedef enum ExprKind {
    EXPR_INT = 0,
    EXPR_FLOAT,
    EXPR_STRING,
    EXPR_INTERP,
    EXPR_CHAR,
    EXPR_BOOL,
    EXPR_NULL,
    EXPR_IDENT,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CAST,
    EXPR_CALL,
    EXPR_FIELD,
    EXPR_INDEX,
    EXPR_SIZEOF,
    EXPR_STRUCT_LIT,
    EXPR_ARRAY_LIT,
    EXPR_AWAIT,
    EXPR_TRY,
    EXPR_OR_ELSE
} ExprKind;

typedef struct Expr Expr;

typedef struct InterpPart {
    bool is_expr;
    StrView text; /* !is_expr */
    Expr *expr;   /* is_expr */
} InterpPart;

typedef struct CallArg {
    StrView name;   /* empty if positional */
    Expr *value;
    SourceSpan span;
} CallArg;

typedef struct StructInitItem {
    StrView name;
    Expr *value;
    SourceSpan span;
} StructInitItem;

struct Expr {
    ExprKind kind;
    SourceSpan span;
    Type *resolved_type;
    int32_t sym_id;        /* symbol id for ident / callee / enum ctor / struct lit */
    int32_t variant_index; /* >= 0 for enum variant constructor calls/fields */

    union {
        struct {
            StrView raw;
        } int_lit;

        struct {
            StrView raw;
        } float_lit;

        struct {
            StrView value; /* decoded UTF-8 bytes */
            bool has_interp;
        } str_lit;

        struct {
            InterpPart *parts;
            size_t part_count;
        } interp;

        struct {
            uint32_t codepoint;
        } char_lit;

        struct {
            bool value;
        } bool_lit;

        struct {
            StrView name;
            TypeRef **type_args;
            size_t type_arg_count;
        } ident;

        struct {
            TokenKind op;
            Expr *operand;
        } unary;

        struct {
            TokenKind op;
            Expr *lhs;
            Expr *rhs;
        } binary;

        struct {
            Expr *expr;
            TypeRef *target;
        } cast;

        struct {
            Expr *callee;
            CallArg *args;
            size_t arg_count;
            bool is_enum_ctor; /* populated by sema */
            TypeRef **type_args;   /* generic call site args, e.g. id<i32>(x) */
            size_t type_arg_count;
        } call;

        struct {
            Expr *object;
            StrView field;
            TypeRef **type_args;
            size_t type_arg_count;
            uint32_t field_offset; /* populated by sema for TY_STRUCT */
            bool is_enum_unit;     /* populated by sema for Enum.UnitVariant */
            bool is_ui_value;      /* populated by sema for Window.id.value */
            bool is_ui_text;       /* populated by sema for Window.id.text */
            int32_t ui_widget_id;  /* valid when is_ui_value or is_ui_text */
        } field;

        struct {
            Expr *object;
            Expr *index;
        } index;

        struct {
            TypeRef *target;
            Type *resolved_target; /* populated by sema */
        } sizeof_expr;

        struct {
            StrView type_name;
            TypeRef **type_args;
            size_t type_arg_count;
            StructInitItem *items;
            size_t item_count;
        } struct_lit;

        struct {
            Expr **elems;
            size_t elem_count;
            bool is_repeat;
            uint32_t repeat_count;
        } array_lit;

        struct {
            Expr *expr;
            struct Stmt *fallback; /* STMT_BLOCK */
        } or_else;
    } as;
};

typedef enum PatternKind {
    PAT_WILDCARD = 0,
    PAT_INT,
    PAT_BOOL,
    PAT_CHAR,
    PAT_VARIANT /* Ok(x), Err(e), Some(x), None, Enum.Variant(x, y) */
} PatternKind;

typedef struct PatternBinding {
    StrView name;
    SourceSpan span;
    int32_t sym_id; /* populated by sema */
} PatternBinding;

typedef struct Pattern {
    PatternKind kind;
    SourceSpan span;
    bool is_neg;
    StrView raw_lit;
    uint32_t char_cp;
    bool bool_val;
    StrView enum_name;    /* optional qualifier, e.g. "Msg" in Msg.Quit */
    StrView variant_name; /* e.g. "Ok", "Err", "Some", "None", "Quit" */
    PatternBinding *bindings;
    size_t binding_count;
    int32_t variant_index; /* populated by sema */
} Pattern;

typedef struct Stmt Stmt;

typedef struct MatchArm {
    Pattern pattern;
    Stmt *body;    /* STMT_BLOCK */
    Expr *expr;    /* non-NULL if expression arm */
    SourceSpan span;
} MatchArm;

typedef enum StmtKind {
    STMT_BLOCK = 0,
    STMT_LET,
    STMT_CONST,
    STMT_RETURN,
    STMT_DEFER,
    STMT_IF,
    STMT_MATCH,
    STMT_WHILE,
    STMT_FOR,
    STMT_ASM,
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_ASSIGN,
    STMT_EXPR
} StmtKind;

struct Stmt {
    StmtKind kind;
    SourceSpan span;

    union {
        struct {
            Stmt **stmts;
            size_t count;
        } block;

        struct {
            bool is_mut; /* false = let, true = var */
            StrView name;
            TypeRef *type_ann; /* optional */
            Expr *init;
            int32_t sym_id;
        } let_decl;

        struct {
            StrView name;
            TypeRef *type_ann; /* optional */
            Expr *init;
            int32_t sym_id;
        } const_decl;

        struct {
            Expr *value; /* optional (NULL for bare return) */
        } ret;

        struct {
            Stmt *body; /* STMT_BLOCK or STMT_EXPR */
        } defer_stmt;

        struct {
            Expr *cond;
            Stmt *then_blk;
            Stmt *else_blk; /* NULL, STMT_BLOCK, or STMT_IF */
        } if_stmt;

        struct {
            Expr *scrutinee;
            MatchArm *arms;
            size_t arm_count;
        } match_stmt;

        struct {
            Expr *cond;
            Stmt *body;
        } while_stmt;

        struct {
            StrView var_name;
            SourceSpan var_span;
            int32_t var_sym_id;
            bool is_range;
            bool inclusive; /* true for ..= */
            Expr *start;    /* range start OR iterable array/slice */
            Expr *end;      /* range end (when is_range) */
            Stmt *body;
        } for_stmt;

        struct {
            StrView raw_asm;
        } asm_stmt;

        struct {
            TokenKind op; /* TOK_ASSIGN or compound assign */
            Expr *target;
            Expr *value;
            int32_t ui_widget_id; /* >= 0 when assigning Window.id.text/.value */
            bool ui_is_value;     /* false = .text, true = .value */
        } assign;

        struct {
            Expr *expr;
        } expr_stmt;
    } as;
};

typedef struct Param {
    StrView name;
    TypeRef *type_ann;
    SourceSpan span;
    int32_t sym_id;
} Param;

typedef struct StructFieldDecl {
    StrView name;
    TypeRef *type_ann;
    SourceSpan span;
} StructFieldDecl;

typedef struct EnumVariantDecl {
    StrView name;
    SourceSpan span;
    TypeRef **payload_types;
    size_t payload_count;
} EnumVariantDecl;

typedef enum DeclKind {
    DECL_CONST = 0,
    DECL_EXTERN_FN,
    DECL_FN,
    DECL_STRUCT,
    DECL_ENUM,
    DECL_USE,
    DECL_STATE,
    DECL_EVENT,
    DECL_TRAIT,
    DECL_IMPL
} DeclKind;

typedef struct Decl {
    DeclKind kind;
    SourceSpan span;
    StrView name;
    int32_t sym_id;

    union {
        struct {
            TypeRef *type_ann;
            Expr *init;
        } const_decl;

        struct {
            StrView lib_name;
            Param *params;
            size_t param_count;
            TypeRef *ret_type; /* NULL means void */
        } extern_fn;

        struct {
            Param *params;
            size_t param_count;
            TypeRef *ret_type; /* NULL means void */
            Stmt *body;
            bool is_async;
            StrView *type_params; /* e.g. fn id<T>(x: T) -> T */
            size_t type_param_count;
        } fn_decl;

        struct {
            bool is_packed;
            StrView *type_params;
            size_t type_param_count;
            StructFieldDecl *fields;
            size_t field_count;
        } struct_decl;

        struct {
            EnumVariantDecl *variants;
            size_t variant_count;
        } enum_decl;

        struct {
            bool is_ui;       /* true for `use ui "file.czi"` */
            StrView ui_path;  /* path string when is_ui */
            StrView mod_path; /* dotted module path, e.g. "std.fs" or "sensor" */
            StrView alias;    /* optional `as name` */
        } use_decl;

        struct {
            TypeRef *type_ann;
            Expr *init;
        } state_decl;

        struct {
            StrView window_name;
            StrView widget_id;   /* empty for window lifecycle events like `on Counter.load` */
            StrView event_name;  /* e.g. "load", "click" */
            int32_t resolved_widget_id; /* -1 for window lifecycle */
            Stmt *body;
        } event_decl;

        struct {
            StrView *method_names;
            size_t method_count;
        } trait_decl;

        struct {
            StrView trait_name;
            StrView target_name;
            struct Decl **methods;
            size_t method_count;
        } impl_decl;
    } as;
} Decl;

typedef struct Program {
    Decl **decls;
    size_t decl_count;
    Arena *arena;
} Program;

#endif /* CZ_FRONTEND_AST_H */
