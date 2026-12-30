#ifndef CZ_FRONTEND_PARSER_INTERNAL_H
#define CZ_FRONTEND_PARSER_INTERNAL_H

#include "parser.h"
#include "../common/limits.h"

#define CZ_MAX_COND_DEPTH 32u

typedef struct CondFrame {
    bool parent_active;
    bool branch_taken;
    bool cur_active;
    bool saw_else;
} CondFrame;

typedef struct Parser {
    const TokenVec *tokens;
    size_t pos;
    StrView source_text;
    TargetInfo target;
    Arena *arena;
    DiagList *diags;
    bool panic;
    bool allow_struct_lit;
    CondFrame cond_stack[CZ_MAX_COND_DEPTH];
    uint32_t cond_depth;
    uint32_t recursion_depth;
} Parser;

/* Shared parser utilities implemented in parser.c */
Stmt *ps_parse_block(Parser *p);
const Token *ps_cur(const Parser *p);
const Token *ps_peek(const Parser *p, size_t ahead);
bool ps_at_eof(const Parser *p);
const Token *ps_advance(Parser *p);
bool ps_check(const Parser *p, TokenKind k);
bool ps_match(Parser *p, TokenKind k);
void ps_skip_terms(Parser *p);
void ps_err_at(Parser *p, uint16_t code, SourceSpan sp, const char *msg);
const Token *ps_expect(Parser *p, TokenKind k, uint16_t code, const char *msg);
Expr *ps_alloc_expr(Parser *p, ExprKind kind, SourceSpan sp);
TypeRef *ps_alloc_typeref(Parser *p, TypeRefKind kind, SourceSpan sp);
int ps_hex_digit(char c);
void ps_append_utf8(StrBuf *sb, uint32_t cp);
StrView ps_decode_string_literal(Parser *p, StrView lexeme);
uint32_t ps_decode_char_literal(StrView lexeme);
bool ps_parse_u64_simple(StrView raw, uint64_t *out_val);
bool ps_is_assign_op(TokenKind k);
bool ps_is_cmp_op(TokenKind k);
int ps_infix_lbp(TokenKind k);
TypeRef *ps_parse_type(Parser *p);

/* Expression parser implemented in parser_expr.c */
Expr *ps_parse_expr_bp(Parser *p, int min_bp);

#endif /* CZ_FRONTEND_PARSER_INTERNAL_H */
