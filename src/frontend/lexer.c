#include "lexer.h"

#include <stdlib.h>
#include <string.h>

typedef struct KwEntry {
    const char *text;
    TokenKind kind;
} KwEntry;

static const KwEntry CZ_KEYWORDS[] = {
    { "fn",        TOK_KW_FN },
    { "extern",    TOK_KW_EXTERN },
    { "return",    TOK_KW_RETURN },
    { "let",       TOK_KW_LET },
    { "var",       TOK_KW_VAR },
    { "const",     TOK_KW_CONST },
    { "struct",    TOK_KW_STRUCT },
    { "packed",    TOK_KW_PACKED },
    { "enum",      TOK_KW_ENUM },
    { "if",        TOK_KW_IF },
    { "else",      TOK_KW_ELSE },
    { "match",     TOK_KW_MATCH },
    { "while",     TOK_KW_WHILE },
    { "for",       TOK_KW_FOR },
    { "in",        TOK_KW_IN },
    { "break",     TOK_KW_BREAK },
    { "continue",  TOK_KW_CONTINUE },
    { "defer",     TOK_KW_DEFER },
    { "true",      TOK_KW_TRUE },
    { "false",     TOK_KW_FALSE },
    { "null",      TOK_KW_NULL },
    { "as",        TOK_KW_AS },
    { "sizeof",    TOK_KW_SIZEOF },
    { "asm",       TOK_KW_ASM },
    { "use",       TOK_KW_USE },
    { "ui",        TOK_KW_UI },
    { "window",    TOK_KW_WINDOW },
    { "component", TOK_KW_COMPONENT },
    { "state",     TOK_KW_STATE },
    { "on",        TOK_KW_ON },
    { "trait",     TOK_KW_TRAIT },
    { "impl",      TOK_KW_IMPL },
    { "async",     TOK_KW_ASYNC },
    { "await",     TOK_KW_AWAIT }
};

static bool is_alpha(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool is_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static bool is_hex(unsigned char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool is_bin(unsigned char c) {
    return c == '0' || c == '1';
}

static bool is_alnum(unsigned char c) {
    return is_alpha(c) || is_digit(c);
}

static int hex_val(unsigned char c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

static bool can_end_stmt(TokenKind k) {
    switch (k) {
        case TOK_IDENT:
        case TOK_KW_UI:
        case TOK_INT:
        case TOK_FLOAT:
        case TOK_STRING:
        case TOK_CHAR:
        case TOK_COLOR:
        case TOK_KW_TRUE:
        case TOK_KW_FALSE:
        case TOK_KW_NULL:
        case TOK_KW_RETURN:
        case TOK_KW_BREAK:
        case TOK_KW_CONTINUE:
        case TOK_RPAREN:
        case TOK_RBRACKET:
        case TOK_RBRACE:
        case TOK_QUESTION:
        case TOK_HASH_ELSE:
        case TOK_HASH_ENDIF:
            return true;
        default:
            return false;
    }
}

static bool at_end(const Lexer *lex) {
    return lex->pos >= lex->src.len;
}

static unsigned char peek(const Lexer *lex, size_t ahead) {
    size_t idx = lex->pos + ahead;
    if (idx >= lex->src.len) {
        return '\0';
    }
    return (unsigned char)lex->src.data[idx];
}

static unsigned char advance(Lexer *lex) {
    unsigned char c = (unsigned char)lex->src.data[lex->pos++];
    if (c == '\n') {
        lex->line++;
        lex->col = 1;
    } else if ((c & 0xC0u) != 0x80u) {
        /* Count UTF-8 lead bytes as columns so multibyte chars count once. */
        lex->col++;
    }
    return c;
}

static SourceSpan make_span(const Lexer *lex, uint32_t line, uint32_t col, size_t start, size_t end) {
    SourceSpan sp;
    sp.file = lex->file;
    sp.line = line;
    sp.col = col;
    sp.offset = (uint32_t)start;
    sp.len = (uint32_t)(end >= start ? end - start : 0);
    return sp;
}

static Token make_tok(const Lexer *lex, TokenKind kind, uint32_t line, uint32_t col, size_t start, size_t end) {
    Token tok;
    tok.kind = kind;
    tok.lexeme = str_view(lex->src.data + start, end - start);
    tok.span = make_span(lex, line, col, start, end);
    tok.has_interp = false;
    return tok;
}

static void report_lex_error(
    Lexer *lex,
    uint16_t code,
    uint32_t line,
    uint32_t col,
    size_t start,
    size_t end,
    const char *msg
) {
    if (lex->diags) {
        diag_error(lex->diags, code, make_span(lex, line, col, start, end), lex->src, "%s", msg);
    }
}

static TokenKind lookup_keyword(StrView text, LexerMode mode) {
    size_t count = sizeof(CZ_KEYWORDS) / sizeof(CZ_KEYWORDS[0]);
    for (size_t i = 0; i < count; i++) {
        if (str_eq_cstr(text, CZ_KEYWORDS[i].text)) {
            if (mode == LEX_MODE_CZ && CZ_KEYWORDS[i].kind == TOK_KW_STATE) {
                return TOK_IDENT;
            }
            return CZ_KEYWORDS[i].kind;
        }
    }
    return TOK_IDENT;
}

static bool skip_ws_and_comments(Lexer *lex, bool *saw_newline, uint32_t *nl_line, uint32_t *nl_col, size_t *nl_off) {
    *saw_newline = false;
    while (!at_end(lex)) {
        unsigned char c = peek(lex, 0);
        if (c == ' ' || c == '\t' || c == '\r') {
            advance(lex);
            continue;
        }
        if (c == '\n') {
            if (!*saw_newline) {
                *nl_line = lex->line;
                *nl_col = lex->col;
                *nl_off = lex->pos;
            }
            *saw_newline = true;
            advance(lex);
            continue;
        }
        if (c == '/' && peek(lex, 1) == '/') {
            advance(lex);
            advance(lex);
            while (!at_end(lex) && peek(lex, 0) != '\n') {
                advance(lex);
            }
            continue;
        }
        if (c == '/' && peek(lex, 1) == '*') {
            uint32_t start_line = lex->line;
            uint32_t start_col = lex->col;
            size_t start_off = lex->pos;
            advance(lex);
            advance(lex);
            uint32_t depth = 1;
            while (!at_end(lex) && depth > 0) {
                unsigned char cc = peek(lex, 0);
                if (cc == '/' && peek(lex, 1) == '*') {
                    advance(lex);
                    advance(lex);
                    depth++;
                } else if (cc == '*' && peek(lex, 1) == '/') {
                    advance(lex);
                    advance(lex);
                    depth--;
                } else {
                    if (cc == '\n' && !*saw_newline) {
                        *nl_line = lex->line;
                        *nl_col = lex->col;
                        *nl_off = lex->pos;
                        *saw_newline = true;
                    }
                    advance(lex);
                }
            }
            if (depth > 0) {
                report_lex_error(lex, 4, start_line, start_col, start_off, start_off + 2u,
                                 "komentar blok tidak ditutup");
                return false;
            }
            continue;
        }
        break;
    }
    return true;
}

static bool validate_escape(Lexer *lex) {
    uint32_t esc_line = lex->line;
    uint32_t esc_col = lex->col;
    size_t esc_off = lex->pos;
    if (at_end(lex)) {
        return false;
    }
    unsigned char e = advance(lex);
    switch (e) {
        case 'n':
        case 'r':
        case 't':
        case '\\':
        case '"':
        case '\'':
        case '0':
        case '{':
        case '}':
            return true;
        case 'x': {
            if (!is_hex(peek(lex, 0)) || !is_hex(peek(lex, 1))) {
                report_lex_error(lex, 3, esc_line, esc_col, esc_off, lex->pos,
                                 "escape \\x membutuhkan tepat 2 digit heksadesimal");
                return false;
            }
            advance(lex);
            advance(lex);
            return true;
        }
        case 'u': {
            if (peek(lex, 0) != '{') {
                report_lex_error(lex, 3, esc_line, esc_col, esc_off, lex->pos,
                                 "escape \\u harus menggunakan format \\u{HHHH}");
                return false;
            }
            advance(lex);
            uint32_t digits = 0;
            uint32_t cp = 0;
            while (!at_end(lex) && is_hex(peek(lex, 0))) {
                cp = (cp << 4u) | (uint32_t)hex_val(advance(lex));
                digits++;
            }
            if (digits == 0 || digits > 6 || peek(lex, 0) != '}' ||
                cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                if (peek(lex, 0) == '}') {
                    advance(lex);
                }
                report_lex_error(lex, 3, esc_line, esc_col, esc_off, lex->pos,
                                 "escape Unicode \\u{...} tidak valid");
                return false;
            }
            advance(lex);
            return true;
        }
        default:
            report_lex_error(lex, 3, esc_line, esc_col, esc_off, lex->pos,
                             "escape sequence tidak dikenal");
            return false;
    }
}

static Token scan_string(Lexer *lex, uint32_t line, uint32_t col, size_t start) {
    bool has_interp = false;
    bool had_error = false;
    while (!at_end(lex)) {
        unsigned char c = peek(lex, 0);
        if (c == '"') {
            advance(lex);
            Token tok = make_tok(lex, had_error ? TOK_ERROR : TOK_STRING, line, col, start, lex->pos);
            tok.has_interp = has_interp;
            return tok;
        }
        if (c == '\n') {
            break;
        }
        if (c == '\\') {
            advance(lex);
            if (!validate_escape(lex)) {
                had_error = true;
            }
            continue;
        }
        if (lex->mode == LEX_MODE_CZ && (c == '{' || c == '}')) {
            if (c == '{' && peek(lex, 1) == '{') {
                advance(lex);
                advance(lex);
                continue;
            }
            if (c == '}' && peek(lex, 1) == '}') {
                advance(lex);
                advance(lex);
                continue;
            }
            if (c == '{') {
                has_interp = true;
            }
        }
        advance(lex);
    }
    report_lex_error(lex, 2, line, col, start, lex->pos, "string literal tidak ditutup");
    return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
}

static Token scan_char(Lexer *lex, uint32_t line, uint32_t col, size_t start) {
    bool had_error = false;
    if (at_end(lex) || peek(lex, 0) == '\n' || peek(lex, 0) == '\'') {
        if (peek(lex, 0) == '\'') {
            advance(lex);
        }
        report_lex_error(lex, 2, line, col, start, lex->pos, "character literal kosong atau tidak ditutup");
        return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
    }
    unsigned char c = advance(lex);
    if (c == '\\') {
        if (!validate_escape(lex)) {
            had_error = true;
        }
    } else if (c >= 0x80u) {
        /* Consume remaining UTF-8 continuation bytes of a single codepoint. */
        while (!at_end(lex) && ((peek(lex, 0) & 0xC0u) == 0x80u)) {
            advance(lex);
        }
    }
    if (at_end(lex) || peek(lex, 0) != '\'') {
        report_lex_error(lex, 2, line, col, start, lex->pos, "character literal tidak ditutup");
        return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
    }
    advance(lex);
    return make_tok(lex, had_error ? TOK_ERROR : TOK_CHAR, line, col, start, lex->pos);
}

static Token scan_number(Lexer *lex, uint32_t line, uint32_t col, size_t start, unsigned char first) {
    bool is_float = false;

    if (first == '0' && (peek(lex, 0) == 'x' || peek(lex, 0) == 'X')) {
        advance(lex);
        size_t digits = 0;
        while (!at_end(lex) && (is_hex(peek(lex, 0)) || peek(lex, 0) == '_')) {
            if (peek(lex, 0) != '_') digits++;
            advance(lex);
        }
        if (digits == 0 || is_alnum(peek(lex, 0))) {
            while (!at_end(lex) && is_alnum(peek(lex, 0))) advance(lex);
            report_lex_error(lex, 5, line, col, start, lex->pos, "format literal heksadesimal tidak valid");
            return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
        }
        return make_tok(lex, TOK_INT, line, col, start, lex->pos);
    }

    if (first == '0' && (peek(lex, 0) == 'b' || peek(lex, 0) == 'B')) {
        advance(lex);
        size_t digits = 0;
        while (!at_end(lex) && (is_bin(peek(lex, 0)) || peek(lex, 0) == '_')) {
            if (peek(lex, 0) != '_') digits++;
            advance(lex);
        }
        if (digits == 0 || is_alnum(peek(lex, 0))) {
            while (!at_end(lex) && is_alnum(peek(lex, 0))) advance(lex);
            report_lex_error(lex, 5, line, col, start, lex->pos, "format literal biner tidak valid");
            return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
        }
        return make_tok(lex, TOK_INT, line, col, start, lex->pos);
    }

    while (!at_end(lex) && (is_digit(peek(lex, 0)) || peek(lex, 0) == '_')) {
        advance(lex);
    }

    /* Do not consume '..' range operator as a decimal point. */
    if (peek(lex, 0) == '.' && peek(lex, 1) != '.' && is_digit(peek(lex, 1))) {
        is_float = true;
        advance(lex);
        while (!at_end(lex) && (is_digit(peek(lex, 0)) || peek(lex, 0) == '_')) {
            advance(lex);
        }
    }

    if (peek(lex, 0) == 'e' || peek(lex, 0) == 'E') {
        is_float = true;
        advance(lex);
        if (peek(lex, 0) == '+' || peek(lex, 0) == '-') {
            advance(lex);
        }
        size_t exp_digits = 0;
        while (!at_end(lex) && (is_digit(peek(lex, 0)) || peek(lex, 0) == '_')) {
            if (peek(lex, 0) != '_') exp_digits++;
            advance(lex);
        }
        if (exp_digits == 0) {
            report_lex_error(lex, 5, line, col, start, lex->pos, "eksponen float tidak valid");
            return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
        }
    }

    if (is_alpha(peek(lex, 0))) {
        while (!at_end(lex) && is_alnum(peek(lex, 0))) advance(lex);
        report_lex_error(lex, 5, line, col, start, lex->pos, "akhiran literal angka tidak valid");
        return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
    }

    return make_tok(lex, is_float ? TOK_FLOAT : TOK_INT, line, col, start, lex->pos);
}

static Token scan_hash(Lexer *lex, uint32_t line, uint32_t col, size_t start) {
    if (lex->mode == LEX_MODE_CZI) {
        size_t digits = 0;
        while (!at_end(lex) && is_hex(peek(lex, 0))) {
            advance(lex);
            digits++;
        }
        if ((digits != 6u && digits != 8u) || is_alnum(peek(lex, 0))) {
            while (!at_end(lex) && is_alnum(peek(lex, 0))) advance(lex);
            report_lex_error(lex, 5, line, col, start, lex->pos,
                             "color literal harus berformat #RRGGBB atau #RRGGBBAA");
            return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
        }
        return make_tok(lex, TOK_COLOR, line, col, start, lex->pos);
    }

    while (!at_end(lex) && is_alpha(peek(lex, 0))) {
        advance(lex);
    }
    StrView word = str_view(lex->src.data + start, lex->pos - start);
    if (str_eq_cstr(word, "#if"))    return make_tok(lex, TOK_HASH_IF, line, col, start, lex->pos);
    if (str_eq_cstr(word, "#elif"))  return make_tok(lex, TOK_HASH_ELIF, line, col, start, lex->pos);
    if (str_eq_cstr(word, "#else"))  return make_tok(lex, TOK_HASH_ELSE, line, col, start, lex->pos);
    if (str_eq_cstr(word, "#endif")) return make_tok(lex, TOK_HASH_ENDIF, line, col, start, lex->pos);

    report_lex_error(lex, 1, line, col, start, lex->pos, "direktif praprosesor '#' tidak dikenal");
    return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
}

void lexer_init(Lexer *lex, StrView file, StrView src, LexerMode mode, DiagList *diags) {
    lex->file = file;
    lex->src = src;
    lex->pos = 0;
    lex->line = 1;
    lex->col = 1;
    lex->mode = mode;
    lex->diags = diags;
    lex->paren_depth = 0;
    lex->bracket_depth = 0;
    lex->last_sig = TOK_EOF;
}

static Token finish_tok(Lexer *lex, Token tok) {
    if (tok.kind == TOK_LPAREN) {
        lex->paren_depth++;
    } else if (tok.kind == TOK_RPAREN && lex->paren_depth > 0) {
        lex->paren_depth--;
    } else if (tok.kind == TOK_LBRACKET) {
        lex->bracket_depth++;
    } else if (tok.kind == TOK_RBRACKET && lex->bracket_depth > 0) {
        lex->bracket_depth--;
    }
    if (tok.kind != TOK_ERROR) {
        lex->last_sig = tok.kind;
    }
    return tok;
}

Token lexer_next(Lexer *lex) {
    bool saw_newline = false;
    uint32_t nl_line = lex->line;
    uint32_t nl_col = lex->col;
    size_t nl_off = lex->pos;

    if (!skip_ws_and_comments(lex, &saw_newline, &nl_line, &nl_col, &nl_off)) {
        return make_tok(lex, TOK_ERROR, lex->line, lex->col, lex->pos, lex->pos);
    }

    if (saw_newline && !at_end(lex) &&
        lex->paren_depth == 0 && lex->bracket_depth == 0 &&
        can_end_stmt(lex->last_sig)) {
        Token term;
        term.kind = TOK_TERM;
        term.lexeme = str_view("\n", 1);
        term.span = make_span(lex, nl_line, nl_col, nl_off, nl_off + 1u);
        term.has_interp = false;
        lex->last_sig = TOK_TERM;
        return term;
    }

    if (at_end(lex)) {
        return make_tok(lex, TOK_EOF, lex->line, lex->col, lex->pos, lex->pos);
    }

    uint32_t line = lex->line;
    uint32_t col = lex->col;
    size_t start = lex->pos;
    unsigned char c = advance(lex);

    if (is_alpha(c)) {
        while (!at_end(lex) && is_alnum(peek(lex, 0))) {
            advance(lex);
        }
        StrView ident = str_view(lex->src.data + start, lex->pos - start);
        TokenKind kw = lookup_keyword(ident, lex->mode);
        return finish_tok(lex, make_tok(lex, kw, line, col, start, lex->pos));
    }

    if (is_digit(c)) {
        return finish_tok(lex, scan_number(lex, line, col, start, c));
    }

    if (c == '"') {
        return finish_tok(lex, scan_string(lex, line, col, start));
    }

    if (c == '\'') {
        return finish_tok(lex, scan_char(lex, line, col, start));
    }

    if (c == '#') {
        return finish_tok(lex, scan_hash(lex, line, col, start));
    }

    TokenKind kind = TOK_ERROR;
    switch (c) {
        case '+':
            if (peek(lex, 0) == '=') { advance(lex); kind = TOK_PLUS_EQ; }
            else kind = TOK_PLUS;
            break;
        case '-':
            if (peek(lex, 0) == '>') { advance(lex); kind = TOK_ARROW; }
            else if (peek(lex, 0) == '=') { advance(lex); kind = TOK_MINUS_EQ; }
            else kind = TOK_MINUS;
            break;
        case '*':
            if (peek(lex, 0) == '=') { advance(lex); kind = TOK_STAR_EQ; }
            else kind = TOK_STAR;
            break;
        case '/':
            if (peek(lex, 0) == '=') { advance(lex); kind = TOK_SLASH_EQ; }
            else kind = TOK_SLASH;
            break;
        case '%':
            if (peek(lex, 0) == '=') { advance(lex); kind = TOK_PERCENT_EQ; }
            else kind = TOK_PERCENT;
            break;
        case '&':
            if (peek(lex, 0) == '&') { advance(lex); kind = TOK_AMP_AMP; }
            else if (peek(lex, 0) == '=') { advance(lex); kind = TOK_AMP_EQ; }
            else kind = TOK_AMP;
            break;
        case '|':
            if (peek(lex, 0) == '|') { advance(lex); kind = TOK_PIPE_PIPE; }
            else if (peek(lex, 0) == '=') { advance(lex); kind = TOK_PIPE_EQ; }
            else kind = TOK_PIPE;
            break;
        case '^':
            if (peek(lex, 0) == '=') { advance(lex); kind = TOK_CARET_EQ; }
            else kind = TOK_CARET;
            break;
        case '~': kind = TOK_TILDE; break;
        case '!':
            if (peek(lex, 0) == '=') { advance(lex); kind = TOK_BANG_EQ; }
            else kind = TOK_BANG;
            break;
        case '<':
            if (peek(lex, 0) == '<') {
                advance(lex);
                if (peek(lex, 0) == '=') { advance(lex); kind = TOK_SHL_EQ; }
                else kind = TOK_SHL;
            } else if (peek(lex, 0) == '=') {
                advance(lex);
                kind = TOK_LT_EQ;
            } else {
                kind = TOK_LT;
            }
            break;
        case '>':
            if (peek(lex, 0) == '>') {
                advance(lex);
                if (peek(lex, 0) == '=') { advance(lex); kind = TOK_SHR_EQ; }
                else kind = TOK_SHR;
            } else if (peek(lex, 0) == '=') {
                advance(lex);
                kind = TOK_GT_EQ;
            } else {
                kind = TOK_GT;
            }
            break;
        case '=':
            if (peek(lex, 0) == '=') { advance(lex); kind = TOK_EQ_EQ; }
            else if (peek(lex, 0) == '>') { advance(lex); kind = TOK_FAT_ARROW; }
            else kind = TOK_ASSIGN;
            break;
        case '.':
            if (peek(lex, 0) == '.') {
                advance(lex);
                if (peek(lex, 0) == '=') { advance(lex); kind = TOK_DOT_DOT_EQ; }
                else kind = TOK_DOT_DOT;
            } else {
                kind = TOK_DOT;
            }
            break;
        case ',': kind = TOK_COMMA; break;
        case ':': kind = TOK_COLON; break;
        case ';': kind = TOK_SEMI; break;
        case '?': kind = TOK_QUESTION; break;
        case '(': kind = TOK_LPAREN; break;
        case ')': kind = TOK_RPAREN; break;
        case '{': kind = TOK_LBRACE; break;
        case '}': kind = TOK_RBRACE; break;
        case '[': kind = TOK_LBRACKET; break;
        case ']': kind = TOK_RBRACKET; break;
        default:
            if (c >= 0x80u) {
                while (!at_end(lex) && ((peek(lex, 0) & 0xC0u) == 0x80u)) {
                    advance(lex);
                }
            }
            report_lex_error(lex, 1, line, col, start, lex->pos, "token atau karakter tidak dikenal");
            return make_tok(lex, TOK_ERROR, line, col, start, lex->pos);
    }

    return finish_tok(lex, make_tok(lex, kind, line, col, start, lex->pos));
}

bool lexer_tokenize_all(Lexer *lex, TokenVec *out) {
    out->items = NULL;
    out->count = 0;
    out->cap = 0;
    for (;;) {
        Token tok = lexer_next(lex);
        if (out->count == out->cap) {
            size_t new_cap = out->cap ? out->cap * 2u : 64u;
            Token *grown = (Token *)realloc(out->items, new_cap * sizeof(Token));
            if (!grown) {
                token_vec_destroy(out);
                return false;
            }
            out->items = grown;
            out->cap = new_cap;
        }
        out->items[out->count++] = tok;
        if (tok.kind == TOK_EOF) {
            break;
        }
    }
    return true;
}

void token_vec_destroy(TokenVec *vec) {
    free(vec->items);
    vec->items = NULL;
    vec->count = 0;
    vec->cap = 0;
}

bool token_is_keyword(TokenKind kind) {
    return kind >= TOK_KW_FN && kind <= TOK_KW_ON;
}

const char *token_kind_name(TokenKind kind) {
    switch (kind) {
        case TOK_EOF: return "EOF";
        case TOK_TERM: return "TERM";
        case TOK_ERROR: return "ERROR";
        case TOK_IDENT: return "IDENT";
        case TOK_INT: return "INT";
        case TOK_FLOAT: return "FLOAT";
        case TOK_STRING: return "STRING";
        case TOK_CHAR: return "CHAR";
        case TOK_COLOR: return "COLOR";
        case TOK_KW_FN: return "KW_FN";
        case TOK_KW_EXTERN: return "KW_EXTERN";
        case TOK_KW_RETURN: return "KW_RETURN";
        case TOK_KW_LET: return "KW_LET";
        case TOK_KW_VAR: return "KW_VAR";
        case TOK_KW_CONST: return "KW_CONST";
        case TOK_KW_STRUCT: return "KW_STRUCT";
        case TOK_KW_PACKED: return "KW_PACKED";
        case TOK_KW_ENUM: return "KW_ENUM";
        case TOK_KW_IF: return "KW_IF";
        case TOK_KW_ELSE: return "KW_ELSE";
        case TOK_KW_MATCH: return "KW_MATCH";
        case TOK_KW_WHILE: return "KW_WHILE";
        case TOK_KW_FOR: return "KW_FOR";
        case TOK_KW_IN: return "KW_IN";
        case TOK_KW_BREAK: return "KW_BREAK";
        case TOK_KW_CONTINUE: return "KW_CONTINUE";
        case TOK_KW_DEFER: return "KW_DEFER";
        case TOK_KW_TRUE: return "KW_TRUE";
        case TOK_KW_FALSE: return "KW_FALSE";
        case TOK_KW_NULL: return "KW_NULL";
        case TOK_KW_AS: return "KW_AS";
        case TOK_KW_SIZEOF: return "KW_SIZEOF";
        case TOK_KW_ASM: return "KW_ASM";
        case TOK_KW_USE: return "KW_USE";
        case TOK_KW_UI: return "KW_UI";
        case TOK_KW_WINDOW: return "KW_WINDOW";
        case TOK_KW_COMPONENT: return "KW_COMPONENT";
        case TOK_KW_STATE: return "KW_STATE";
        case TOK_KW_ON: return "KW_ON";
        case TOK_KW_TRAIT: return "KW_TRAIT";
        case TOK_KW_IMPL: return "KW_IMPL";
        case TOK_KW_ASYNC: return "KW_ASYNC";
        case TOK_KW_AWAIT: return "KW_AWAIT";
        case TOK_HASH_IF: return "HASH_IF";
        case TOK_HASH_ELIF: return "HASH_ELIF";
        case TOK_HASH_ELSE: return "HASH_ELSE";
        case TOK_HASH_ENDIF: return "HASH_ENDIF";
        case TOK_PLUS: return "+";
        case TOK_MINUS: return "-";
        case TOK_STAR: return "*";
        case TOK_SLASH: return "/";
        case TOK_PERCENT: return "%";
        case TOK_AMP: return "&";
        case TOK_PIPE: return "|";
        case TOK_CARET: return "^";
        case TOK_TILDE: return "~";
        case TOK_BANG: return "!";
        case TOK_LT: return "<";
        case TOK_GT: return ">";
        case TOK_ASSIGN: return "=";
        case TOK_DOT: return ".";
        case TOK_COMMA: return ",";
        case TOK_COLON: return ":";
        case TOK_SEMI: return ";";
        case TOK_QUESTION: return "?";
        case TOK_LPAREN: return "(";
        case TOK_RPAREN: return ")";
        case TOK_LBRACE: return "{";
        case TOK_RBRACE: return "}";
        case TOK_LBRACKET: return "[";
        case TOK_RBRACKET: return "]";
        case TOK_EQ_EQ: return "==";
        case TOK_BANG_EQ: return "!=";
        case TOK_LT_EQ: return "<=";
        case TOK_GT_EQ: return ">=";
        case TOK_AMP_AMP: return "&&";
        case TOK_PIPE_PIPE: return "||";
        case TOK_SHL: return "<<";
        case TOK_SHR: return ">>";
        case TOK_ARROW: return "->";
        case TOK_FAT_ARROW: return "=>";
        case TOK_DOT_DOT: return "..";
        case TOK_DOT_DOT_EQ: return "..=";
        case TOK_PLUS_EQ: return "+=";
        case TOK_MINUS_EQ: return "-=";
        case TOK_STAR_EQ: return "*=";
        case TOK_SLASH_EQ: return "/=";
        case TOK_PERCENT_EQ: return "%=";
        case TOK_AMP_EQ: return "&=";
        case TOK_PIPE_EQ: return "|=";
        case TOK_CARET_EQ: return "^=";
        case TOK_SHL_EQ: return "<<=";
        case TOK_SHR_EQ: return ">>=";
    }
    return "UNKNOWN";
}
