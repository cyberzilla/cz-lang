#ifndef CZ_FRONTEND_LEXER_H
#define CZ_FRONTEND_LEXER_H

#include "../common/diag.h"
#include "../common/str.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum LexerMode {
    LEX_MODE_CZ = 0,
    LEX_MODE_CZI = 1
} LexerMode;

typedef enum TokenKind {
    TOK_EOF = 0,
    TOK_TERM,
    TOK_ERROR,

    /* Identifiers & literals */
    TOK_IDENT,
    TOK_INT,
    TOK_FLOAT,
    TOK_STRING,
    TOK_CHAR,
    TOK_COLOR,

    /* 30 locked keywords (SPEC_v0.1.md Section 2.4) */
    TOK_KW_FN,
    TOK_KW_EXTERN,
    TOK_KW_RETURN,
    TOK_KW_LET,
    TOK_KW_VAR,
    TOK_KW_CONST,
    TOK_KW_STRUCT,
    TOK_KW_PACKED,
    TOK_KW_ENUM,
    TOK_KW_IF,
    TOK_KW_ELSE,
    TOK_KW_MATCH,
    TOK_KW_WHILE,
    TOK_KW_FOR,
    TOK_KW_IN,
    TOK_KW_BREAK,
    TOK_KW_CONTINUE,
    TOK_KW_DEFER,
    TOK_KW_TRUE,
    TOK_KW_FALSE,
    TOK_KW_NULL,
    TOK_KW_AS,
    TOK_KW_SIZEOF,
    TOK_KW_ASM,
    TOK_KW_USE,
    TOK_KW_UI,
    TOK_KW_WINDOW,
    TOK_KW_COMPONENT,
    TOK_KW_STATE,
    TOK_KW_ON,
    /* v2.0 keywords (generics / traits / async) */
    TOK_KW_TRAIT,
    TOK_KW_IMPL,
    TOK_KW_ASYNC,
    TOK_KW_AWAIT,

    /* Conditional compilation directives (*.cz) */
    TOK_HASH_IF,
    TOK_HASH_ELIF,
    TOK_HASH_ELSE,
    TOK_HASH_ENDIF,

    /* Single-character operators & delimiters */
    TOK_PLUS,
    TOK_MINUS,
    TOK_STAR,
    TOK_SLASH,
    TOK_PERCENT,
    TOK_AMP,
    TOK_PIPE,
    TOK_CARET,
    TOK_TILDE,
    TOK_BANG,
    TOK_LT,
    TOK_GT,
    TOK_ASSIGN,
    TOK_DOT,
    TOK_COMMA,
    TOK_COLON,
    TOK_SEMI,
    TOK_QUESTION,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LBRACKET,
    TOK_RBRACKET,

    /* Multi-character operators */
    TOK_EQ_EQ,
    TOK_BANG_EQ,
    TOK_LT_EQ,
    TOK_GT_EQ,
    TOK_AMP_AMP,
    TOK_PIPE_PIPE,
    TOK_SHL,
    TOK_SHR,
    TOK_ARROW,
    TOK_FAT_ARROW,
    TOK_DOT_DOT,
    TOK_DOT_DOT_EQ,
    TOK_PLUS_EQ,
    TOK_MINUS_EQ,
    TOK_STAR_EQ,
    TOK_SLASH_EQ,
    TOK_PERCENT_EQ,
    TOK_AMP_EQ,
    TOK_PIPE_EQ,
    TOK_CARET_EQ,
    TOK_SHL_EQ,
    TOK_SHR_EQ
} TokenKind;

typedef struct Token {
    TokenKind kind;
    StrView lexeme;
    SourceSpan span;
    bool has_interp; /* true if *.cz string contains unescaped '{' */
} Token;

typedef struct TokenVec {
    Token *items;
    size_t count;
    size_t cap;
} TokenVec;

typedef struct Lexer {
    StrView file;
    StrView src;
    size_t pos;
    uint32_t line;
    uint32_t col;
    LexerMode mode;
    DiagList *diags;
    uint32_t paren_depth;
    uint32_t bracket_depth;
    TokenKind last_sig;
} Lexer;

void lexer_init(Lexer *lex, StrView file, StrView src, LexerMode mode, DiagList *diags);
Token lexer_next(Lexer *lex);
bool lexer_tokenize_all(Lexer *lex, TokenVec *out);
void token_vec_destroy(TokenVec *vec);

const char *token_kind_name(TokenKind kind);
bool token_is_keyword(TokenKind kind);

#endif /* CZ_FRONTEND_LEXER_H */
