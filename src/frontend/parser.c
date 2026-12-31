#include "parser_internal.h"

#include <stdlib.h>
#include <string.h>

const Token *ps_cur(const Parser *p) {
    if (p->pos >= p->tokens->count) {
        return &p->tokens->items[p->tokens->count - 1u];
    }
    return &p->tokens->items[p->pos];
}

const Token *ps_peek(const Parser *p, size_t ahead) {
    size_t idx = p->pos + ahead;
    if (idx >= p->tokens->count) {
        return &p->tokens->items[p->tokens->count - 1u];
    }
    return &p->tokens->items[idx];
}

bool ps_at_eof(const Parser *p) {
    return ps_cur(p)->kind == TOK_EOF;
}

const Token *ps_advance(Parser *p) {
    const Token *t = ps_cur(p);
    if (!ps_at_eof(p)) {
        p->pos++;
    }
    return t;
}

bool ps_check(const Parser *p, TokenKind k) {
    return ps_cur(p)->kind == k;
}

bool ps_match(Parser *p, TokenKind k) {
    if (ps_check(p, k)) {
        ps_advance(p);
        return true;
    }
    return false;
}

void ps_skip_terms(Parser *p) {
    while (ps_check(p, TOK_TERM) || ps_check(p, TOK_SEMI)) {
        ps_advance(p);
    }
}

void ps_err_at(Parser *p, uint16_t code, SourceSpan sp, const char *msg) {
    if (!p->panic && p->diags) {
        diag_error(p->diags, code, sp, p->source_text, "%s", msg);
    }
    p->panic = true;
}

const Token *ps_expect(Parser *p, TokenKind k, uint16_t code, const char *msg) {
    if (ps_check(p, k)) {
        return ps_advance(p);
    }
    ps_err_at(p, code, ps_cur(p)->span, msg);
    return ps_cur(p);
}

static void expect_term(Parser *p) {
    if (ps_check(p, TOK_TERM) || ps_check(p, TOK_SEMI)) {
        ps_skip_terms(p);
        return;
    }
    if (ps_check(p, TOK_RBRACE) || ps_check(p, TOK_EOF)) {
        return;
    }
    ps_err_at(p, 10, ps_cur(p)->span, "diharapkan akhir baris atau ';'");
}

static void sync_stmt(Parser *p) {
    p->panic = false;
    while (!ps_at_eof(p)) {
        TokenKind k = ps_cur(p)->kind;
        if (k == TOK_TERM || k == TOK_SEMI) {
            ps_skip_terms(p);
            return;
        }
        if (k == TOK_RBRACE || k == TOK_KW_LET || k == TOK_KW_VAR || k == TOK_KW_CONST ||
            k == TOK_KW_RETURN || k == TOK_KW_IF || k == TOK_KW_WHILE ||
            k == TOK_KW_BREAK || k == TOK_KW_CONTINUE || k == TOK_KW_FN || k == TOK_KW_EXTERN) {
            return;
        }
        ps_advance(p);
    }
}

static void sync_top(Parser *p) {
    p->panic = false;
    while (!ps_at_eof(p)) {
        TokenKind k = ps_cur(p)->kind;
        if (k == TOK_KW_FN || k == TOK_KW_ASYNC || k == TOK_KW_TRAIT || k == TOK_KW_IMPL ||
            k == TOK_KW_EXTERN || k == TOK_KW_CONST ||
            k == TOK_KW_STRUCT || k == TOK_KW_PACKED || k == TOK_KW_ENUM ||
            k == TOK_KW_USE || k == TOK_KW_ON || k == TOK_KW_STATE ||
            (k == TOK_IDENT && str_eq_cstr(ps_cur(p)->lexeme, "state") && ps_peek(p, 1)->kind == TOK_IDENT) ||
            k == TOK_HASH_IF || k == TOK_HASH_ELIF || k == TOK_HASH_ELSE || k == TOK_HASH_ENDIF) {
            return;
        }
        ps_advance(p);
    }
}

Expr *ps_alloc_expr(Parser *p, ExprKind kind, SourceSpan sp) {
    Expr *e = (Expr *)arena_alloc_zero(p->arena, sizeof(Expr), 8u);
    if (!e) return NULL;
    e->kind = kind;
    e->span = sp;
    e->sym_id = -1;
    e->variant_index = -1;
    return e;
}

static Stmt *alloc_stmt(Parser *p, StmtKind kind, SourceSpan sp) {
    Stmt *s = (Stmt *)arena_alloc_zero(p->arena, sizeof(Stmt), 8u);
    if (!s) return NULL;
    s->kind = kind;
    s->span = sp;
    return s;
}

static Decl *alloc_decl(Parser *p, DeclKind kind, SourceSpan sp) {
    Decl *d = (Decl *)arena_alloc_zero(p->arena, sizeof(Decl), 8u);
    if (!d) return NULL;
    d->kind = kind;
    d->span = sp;
    d->sym_id = -1;
    return d;
}

TypeRef *ps_alloc_typeref(Parser *p, TypeRefKind kind, SourceSpan sp) {
    TypeRef *t = (TypeRef *)arena_alloc_zero(p->arena, sizeof(TypeRef), 8u);
    if (!t) return NULL;
    t->kind = kind;
    t->span = sp;
    return t;
}

int ps_hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
}

void ps_append_utf8(StrBuf *sb, uint32_t cp) {
    if (cp <= 0x7Fu) {
        strbuf_push_char(sb, (char)cp);
    } else if (cp <= 0x7FFu) {
        strbuf_push_char(sb, (char)(0xC0u | (cp >> 6u)));
        strbuf_push_char(sb, (char)(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        strbuf_push_char(sb, (char)(0xE0u | (cp >> 12u)));
        strbuf_push_char(sb, (char)(0x80u | ((cp >> 6u) & 0x3Fu)));
        strbuf_push_char(sb, (char)(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        strbuf_push_char(sb, (char)(0xF0u | (cp >> 18u)));
        strbuf_push_char(sb, (char)(0x80u | ((cp >> 12u) & 0x3Fu)));
        strbuf_push_char(sb, (char)(0x80u | ((cp >> 6u) & 0x3Fu)));
        strbuf_push_char(sb, (char)(0x80u | (cp & 0x3Fu)));
    }
}

StrView ps_decode_string_literal(Parser *p, StrView lexeme) {
    if (lexeme.len < 2u) {
        return str_view("", 0);
    }
    const char *s = lexeme.data + 1u;
    size_t len = lexeme.len - 2u;
    StrBuf sb;
    strbuf_init(&sb);
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '\\' && i + 1u < len) {
            i++;
            switch (s[i]) {
                case 'n':  strbuf_push_char(&sb, '\n'); break;
                case 'r':  strbuf_push_char(&sb, '\r'); break;
                case 't':  strbuf_push_char(&sb, '\t'); break;
                case '\\': strbuf_push_char(&sb, '\\'); break;
                case '"':  strbuf_push_char(&sb, '"'); break;
                case '\'': strbuf_push_char(&sb, '\''); break;
                case '0':  strbuf_push_char(&sb, '\0'); break;
                case '{':  strbuf_push_char(&sb, '{'); break;
                case '}':  strbuf_push_char(&sb, '}'); break;
                case 'x': {
                    if (i + 2u < len) {
                        uint8_t byte = (uint8_t)((ps_hex_digit(s[i + 1u]) << 4) | ps_hex_digit(s[i + 2u]));
                        strbuf_push_char(&sb, (char)byte);
                        i += 2u;
                    }
                    break;
                }
                case 'u': {
                    if (i + 1u < len && s[i + 1u] == '{') {
                        i += 2u;
                        uint32_t cp = 0;
                        while (i < len && s[i] != '}') {
                            cp = (cp << 4u) | (uint32_t)ps_hex_digit(s[i]);
                            i++;
                        }
                        ps_append_utf8(&sb, cp);
                    }
                    break;
                }
                default:
                    strbuf_push_char(&sb, s[i]);
                    break;
            }
        } else if ((c == '{' || c == '}') && i + 1u < len && s[i + 1u] == c) {
            strbuf_push_char(&sb, c);
            i++;
        } else {
            strbuf_push_char(&sb, c);
        }
    }
    char *copy = arena_cstrdup(p->arena, sb.data ? sb.data : "", sb.len);
    size_t out_len = sb.len;
    strbuf_destroy(&sb);
    return str_view(copy ? copy : "", out_len);
}

uint32_t ps_decode_char_literal(StrView lexeme) {
    if (lexeme.len < 3u) return 0;
    const unsigned char *s = (const unsigned char *)(lexeme.data + 1u);
    size_t len = lexeme.len - 2u;
    if (s[0] == '\\' && len >= 2u) {
        switch (s[1]) {
            case 'n':  return '\n';
            case 'r':  return '\r';
            case 't':  return '\t';
            case '\\': return '\\';
            case '"':  return '"';
            case '\'': return '\'';
            case '0':  return '\0';
            case 'x':
                if (len >= 4u) {
                    return (uint32_t)((ps_hex_digit((char)s[2]) << 4) | ps_hex_digit((char)s[3]));
                }
                return 0;
            case 'u': {
                uint32_t cp = 0;
                for (size_t i = 3u; i < len && s[i] != '}'; i++) {
                    cp = (cp << 4u) | (uint32_t)ps_hex_digit((char)s[i]);
                }
                return cp;
            }
            default: return (uint32_t)s[1];
        }
    }
    if (s[0] < 0x80u) return (uint32_t)s[0];
    if ((s[0] & 0xE0u) == 0xC0u && len >= 2u) {
        return ((uint32_t)(s[0] & 0x1Fu) << 6u) | (uint32_t)(s[1] & 0x3Fu);
    }
    if ((s[0] & 0xF0u) == 0xE0u && len >= 3u) {
        return ((uint32_t)(s[0] & 0x0Fu) << 12u) |
               ((uint32_t)(s[1] & 0x3Fu) << 6u) |
               (uint32_t)(s[2] & 0x3Fu);
    }
    if ((s[0] & 0xF8u) == 0xF0u && len >= 4u) {
        return ((uint32_t)(s[0] & 0x07u) << 18u) |
               ((uint32_t)(s[1] & 0x3Fu) << 12u) |
               ((uint32_t)(s[2] & 0x3Fu) << 6u) |
               (uint32_t)(s[3] & 0x3Fu);
    }
    return 0;
}

bool ps_parse_u64_simple(StrView raw, uint64_t *out_val) {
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

bool ps_is_assign_op(TokenKind k) {
    switch (k) {
        case TOK_ASSIGN:
        case TOK_PLUS_EQ:
        case TOK_MINUS_EQ:
        case TOK_STAR_EQ:
        case TOK_SLASH_EQ:
        case TOK_PERCENT_EQ:
        case TOK_AMP_EQ:
        case TOK_PIPE_EQ:
        case TOK_CARET_EQ:
        case TOK_SHL_EQ:
        case TOK_SHR_EQ:
            return true;
        default:
            return false;
    }
}

bool ps_is_cmp_op(TokenKind k) {
    switch (k) {
        case TOK_EQ_EQ:
        case TOK_BANG_EQ:
        case TOK_LT:
        case TOK_LT_EQ:
        case TOK_GT:
        case TOK_GT_EQ:
            return true;
        default:
            return false;
    }
}

int ps_infix_lbp(TokenKind k) {
    switch (k) {
        case TOK_PIPE_PIPE:  return 30;
        case TOK_AMP_AMP:    return 40;
        case TOK_EQ_EQ:
        case TOK_BANG_EQ:
        case TOK_LT:
        case TOK_LT_EQ:
        case TOK_GT:
        case TOK_GT_EQ:      return 50;
        case TOK_PIPE:       return 60;
        case TOK_CARET:      return 70;
        case TOK_AMP:        return 80;
        case TOK_SHL:
        case TOK_SHR:        return 90;
        case TOK_PLUS:
        case TOK_MINUS:      return 100;
        case TOK_STAR:
        case TOK_SLASH:
        case TOK_PERCENT:    return 110;
        case TOK_KW_AS:      return 120;
        case TOK_LPAREN:
        case TOK_LBRACKET:
        case TOK_DOT:
        case TOK_QUESTION:   return 140;
        default:             return 0;
    }
}

static bool is_cond_active(const Parser *p) {
    if (p->cond_depth == 0) return true;
    return p->cond_stack[p->cond_depth - 1u].cur_active;
}

static bool eval_cond_expr(Parser *p) {
    const Token *tgt = ps_expect(p, TOK_IDENT, 14, "diharapkan 'target' pada direktif #if/#elif");
    ps_expect(p, TOK_DOT, 14, "diharapkan '.' setelah 'target'");
    const Token *prop = ps_expect(p, TOK_IDENT, 14, "diharapkan nama properti target ('os' atau 'arch')");
    TokenKind op = ps_cur(p)->kind;
    if (op != TOK_EQ_EQ && op != TOK_BANG_EQ) {
        ps_err_at(p, 14, ps_cur(p)->span, "diharapkan '==' atau '!=' pada direktif #if/#elif");
        return false;
    }
    ps_advance(p);
    const Token *val_tok = ps_expect(p, TOK_STRING, 14, "diharapkan string literal pada direktif #if/#elif");
    StrView val = (val_tok->kind == TOK_STRING) ? ps_decode_string_literal(p, val_tok->lexeme) : str_view("", 0);
    expect_term(p);

    if (!str_eq_cstr(tgt->lexeme, "target")) {
        ps_err_at(p, 14, tgt->span, "hanya 'target.os' dan 'target.arch' yang didukung");
        return false;
    }
    const char *actual = NULL;
    if (str_eq_cstr(prop->lexeme, "os")) {
        actual = p->target.os ? p->target.os : "windows";
    } else if (str_eq_cstr(prop->lexeme, "arch")) {
        actual = p->target.arch ? p->target.arch : "x86_64";
    } else {
        ps_err_at(p, 14, prop->span, "properti target tidak dikenal (gunakan 'os' atau 'arch')");
        return false;
    }
    bool eq = str_eq_cstr(val, actual);
    return (op == TOK_EQ_EQ) ? eq : !eq;
}

static bool handle_cond_directive(Parser *p) {
    const Token *t = ps_cur(p);
    if (t->kind == TOK_HASH_IF) {
        ps_advance(p);
        if (p->cond_depth >= CZ_MAX_COND_DEPTH) {
            ps_err_at(p, 14, t->span, "nesting #if terlalu dalam");
            return true;
        }
        bool parent = is_cond_active(p);
        bool cond = eval_cond_expr(p);
        CondFrame f;
        f.parent_active = parent;
        f.branch_taken = cond;
        f.cur_active = parent && cond;
        f.saw_else = false;
        p->cond_stack[p->cond_depth++] = f;
        return true;
    }
    if (t->kind == TOK_HASH_ELIF) {
        ps_advance(p);
        if (p->cond_depth == 0 || p->cond_stack[p->cond_depth - 1u].saw_else) {
            ps_err_at(p, 14, t->span, "direktif #elif tanpa #if yang cocok");
            return true;
        }
        CondFrame *f = &p->cond_stack[p->cond_depth - 1u];
        bool cond = eval_cond_expr(p);
        f->cur_active = f->parent_active && !f->branch_taken && cond;
        if (cond) f->branch_taken = true;
        return true;
    }
    if (t->kind == TOK_HASH_ELSE) {
        ps_advance(p);
        expect_term(p);
        if (p->cond_depth == 0 || p->cond_stack[p->cond_depth - 1u].saw_else) {
            ps_err_at(p, 14, t->span, "direktif #else tanpa #if yang cocok");
            return true;
        }
        CondFrame *f = &p->cond_stack[p->cond_depth - 1u];
        f->cur_active = f->parent_active && !f->branch_taken;
        f->branch_taken = true;
        f->saw_else = true;
        return true;
    }
    if (t->kind == TOK_HASH_ENDIF) {
        ps_advance(p);
        expect_term(p);
        if (p->cond_depth == 0) {
            ps_err_at(p, 14, t->span, "direktif #endif tanpa #if pembuka");
            return true;
        }
        p->cond_depth--;
        return true;
    }
    return false;
}

TypeRef *ps_parse_type(Parser *p);

static TypeRef *parse_type_impl(Parser *p) {
    const Token *t = ps_cur(p);
    if (ps_match(p, TOK_STAR)) {
        TypeRef *elem = ps_parse_type(p);
        TypeRef *tr = ps_alloc_typeref(p, TYPEREF_PTR, t->span);
        tr->elem = elem;
        return tr;
    }
    if (ps_match(p, TOK_LBRACKET)) {
        if (ps_match(p, TOK_RBRACKET)) {
            TypeRef *elem = ps_parse_type(p);
            TypeRef *tr = ps_alloc_typeref(p, TYPEREF_SLICE, t->span);
            tr->elem = elem;
            return tr;
        }
        const Token *len_tok = ps_expect(p, TOK_INT, 10, "diharapkan ukuran integer konstan pada '[N]T'");
        uint64_t arr_len = 0;
        if (len_tok->kind == TOK_INT && !ps_parse_u64_simple(len_tok->lexeme, &arr_len)) {
            ps_err_at(p, 28, len_tok->span, "ukuran array terlalu besar");
        }
        ps_expect(p, TOK_RBRACKET, 11, "diharapkan ']' pada tipe array");
        TypeRef *elem = ps_parse_type(p);
        TypeRef *tr = ps_alloc_typeref(p, TYPEREF_ARRAY, t->span);
        tr->elem = elem;
        tr->array_len = arr_len;
        return tr;
    }
    if (ps_match(p, TOK_QUESTION)) {
        TypeRef *elem = ps_parse_type(p);
        TypeRef *tr = ps_alloc_typeref(p, TYPEREF_OPTIONAL, t->span);
        tr->elem = elem;
        return tr;
    }
    if (ps_check(p, TOK_IDENT)) {
        ps_advance(p);
        if (ps_match(p, TOK_LT)) {
            TypeRef **tmp = NULL;
            size_t count = 0, cap = 0;
            if (!ps_check(p, TOK_GT)) {
                for (;;) {
                    TypeRef *arg = ps_parse_type(p);
                    if (count == cap) {
                        size_t new_cap = cap ? cap * 2u : 2u;
                        TypeRef **grown = (TypeRef **)realloc(tmp, new_cap * sizeof(TypeRef *));
                        if (!grown) { free(tmp); return NULL; }
                        tmp = grown;
                        cap = new_cap;
                    }
                    tmp[count++] = arg;
                    if (ps_match(p, TOK_COMMA)) {
                        if (ps_check(p, TOK_GT)) break;
                        continue;
                    }
                    break;
                }
            }
            ps_expect(p, TOK_GT, 11, "diharapkan '>' penutup argumen tipe generik");
            TypeRef *tr = ps_alloc_typeref(p, TYPEREF_GENERIC, t->span);
            tr->name = t->lexeme;
            tr->type_arg_count = count;
            if (count > 0) {
                tr->type_args = (TypeRef **)arena_alloc(p->arena, count * sizeof(TypeRef *), 8u);
                if (tr->type_args) memcpy(tr->type_args, tmp, count * sizeof(TypeRef *));
            }
            free(tmp);
            return tr;
        }
        TypeRef *tr = ps_alloc_typeref(p, TYPEREF_NAME, t->span);
        tr->name = t->lexeme;
        return tr;
    }
    ps_err_at(p, 10, t->span, "diharapkan nama tipe");
    return NULL;
}

TypeRef *ps_parse_type(Parser *p) {
    if (p->recursion_depth >= CZ_MAX_PARSE_DEPTH) {
        ps_err_at(p, 15, ps_cur(p)->span, "kedalaman nesting tipe melebihi batas (256)");
        return NULL;
    }
    p->recursion_depth++;
    TypeRef *r = parse_type_impl(p);
    p->recursion_depth--;
    return r;
}


static Stmt *parse_block(Parser *p);

static Pattern parse_pattern(Parser *p) {
    Pattern pat;
    memset(&pat, 0, sizeof(pat));
    pat.span = ps_cur(p)->span;
    pat.variant_index = -1;

    if (ps_check(p, TOK_IDENT) && str_eq_cstr(ps_cur(p)->lexeme, "_")) {
        ps_advance(p);
        pat.kind = PAT_WILDCARD;
        return pat;
    }
    if (ps_check(p, TOK_KW_TRUE) || ps_check(p, TOK_KW_FALSE)) {
        pat.kind = PAT_BOOL;
        pat.bool_val = (ps_advance(p)->kind == TOK_KW_TRUE);
        return pat;
    }
    if (ps_check(p, TOK_MINUS) && ps_peek(p, 1)->kind == TOK_INT) {
        ps_advance(p);
        pat.kind = PAT_INT;
        pat.is_neg = true;
        pat.raw_lit = ps_advance(p)->lexeme;
        return pat;
    }
    if (ps_check(p, TOK_INT)) {
        pat.kind = PAT_INT;
        pat.raw_lit = ps_advance(p)->lexeme;
        return pat;
    }
    if (ps_check(p, TOK_CHAR)) {
        pat.kind = PAT_CHAR;
        pat.char_cp = ps_decode_char_literal(ps_advance(p)->lexeme);
        return pat;
    }
    if (ps_check(p, TOK_IDENT)) {
        const Token *first = ps_advance(p);
        pat.kind = PAT_VARIANT;
        if (ps_match(p, TOK_DOT)) {
            pat.enum_name = first->lexeme;
            const Token *vtok = ps_expect(p, TOK_IDENT, 10, "diharapkan nama varian setelah '.'");
            pat.variant_name = vtok->lexeme;
        } else {
            pat.variant_name = first->lexeme;
        }
        if (ps_match(p, TOK_LPAREN)) {
            PatternBinding *tmp = NULL;
            size_t count = 0, cap = 0;
            if (!ps_check(p, TOK_RPAREN)) {
                for (;;) {
                    const Token *b = ps_expect(p, TOK_IDENT, 10, "diharapkan nama binding pada pola varian");
                    if (count == cap) {
                        size_t new_cap = cap ? cap * 2u : 2u;
                        PatternBinding *grown = (PatternBinding *)realloc(tmp, new_cap * sizeof(PatternBinding));
                        if (!grown) { free(tmp); break; }
                        tmp = grown;
                        cap = new_cap;
                    }
                    tmp[count].name = b->lexeme;
                    tmp[count].span = b->span;
                    tmp[count].sym_id = -1;
                    count++;
                    if (ps_match(p, TOK_COMMA)) {
                        if (ps_check(p, TOK_RPAREN)) break;
                        continue;
                    }
                    break;
                }
            }
            ps_expect(p, TOK_RPAREN, 11, "diharapkan ')' penutup pola varian");
            pat.binding_count = count;
            if (count > 0) {
                pat.bindings = (PatternBinding *)arena_alloc(p->arena, count * sizeof(PatternBinding), 8u);
                if (pat.bindings) memcpy(pat.bindings, tmp, count * sizeof(PatternBinding));
            }
            free(tmp);
        }
        return pat;
    }
    ps_err_at(p, 12, ps_cur(p)->span, "pola 'match' tidak valid");
    return pat;
}

static Stmt *parse_stmt(Parser *p);

static Stmt *parse_stmt_impl(Parser *p) {
    const Token *t = ps_cur(p);
    switch (t->kind) {
        case TOK_LBRACE:
            return parse_block(p);

        case TOK_KW_LET:
        case TOK_KW_VAR: {
            bool is_mut = (t->kind == TOK_KW_VAR);
            ps_advance(p);
            const Token *name = ps_expect(p, TOK_IDENT, 10, "diharapkan nama variabel");
            TypeRef *type_ann = NULL;
            if (ps_match(p, TOK_COLON)) {
                type_ann = ps_parse_type(p);
            }
            ps_expect(p, TOK_ASSIGN, 10, "diharapkan '=' pada inisialisasi variabel");
            Expr *init = ps_parse_expr_bp(p, 0);
            expect_term(p);

            Stmt *s = alloc_stmt(p, STMT_LET, t->span);
            s->as.let_decl.is_mut = is_mut;
            s->as.let_decl.name = name->lexeme;
            s->as.let_decl.type_ann = type_ann;
            s->as.let_decl.init = init;
            s->as.let_decl.sym_id = -1;
            return s;
        }

        case TOK_KW_CONST: {
            ps_advance(p);
            const Token *name = ps_expect(p, TOK_IDENT, 10, "diharapkan nama konstanta");
            TypeRef *type_ann = NULL;
            if (ps_match(p, TOK_COLON)) {
                type_ann = ps_parse_type(p);
            }
            ps_expect(p, TOK_ASSIGN, 10, "diharapkan '=' pada deklarasi const");
            Expr *init = ps_parse_expr_bp(p, 0);
            expect_term(p);

            Stmt *s = alloc_stmt(p, STMT_CONST, t->span);
            s->as.const_decl.name = name->lexeme;
            s->as.const_decl.type_ann = type_ann;
            s->as.const_decl.init = init;
            s->as.const_decl.sym_id = -1;
            return s;
        }

        case TOK_KW_RETURN: {
            ps_advance(p);
            Expr *val = NULL;
            if (!ps_check(p, TOK_TERM) && !ps_check(p, TOK_SEMI) && !ps_check(p, TOK_RBRACE) && !ps_at_eof(p)) {
                val = ps_parse_expr_bp(p, 0);
            }
            expect_term(p);
            Stmt *s = alloc_stmt(p, STMT_RETURN, t->span);
            s->as.ret.value = val;
            return s;
        }

        case TOK_KW_IF: {
            ps_advance(p);
            p->allow_struct_lit = false;
            Expr *cond = ps_parse_expr_bp(p, 0);
            p->allow_struct_lit = true;
            Stmt *then_blk = parse_block(p);
            Stmt *else_blk = NULL;
            size_t saved = p->pos;
            ps_skip_terms(p);
            if (ps_match(p, TOK_KW_ELSE)) {
                if (ps_check(p, TOK_KW_IF)) {
                    else_blk = parse_stmt(p);
                } else {
                    else_blk = parse_block(p);
                }
            } else {
                p->pos = saved;
            }
            Stmt *s = alloc_stmt(p, STMT_IF, t->span);
            s->as.if_stmt.cond = cond;
            s->as.if_stmt.then_blk = then_blk;
            s->as.if_stmt.else_blk = else_blk;
            return s;
        }

        case TOK_KW_WHILE: {
            ps_advance(p);
            p->allow_struct_lit = false;
            Expr *cond = ps_parse_expr_bp(p, 0);
            p->allow_struct_lit = true;
            Stmt *body = parse_block(p);
            Stmt *s = alloc_stmt(p, STMT_WHILE, t->span);
            s->as.while_stmt.cond = cond;
            s->as.while_stmt.body = body;
            return s;
        }

        case TOK_KW_BREAK:
            ps_advance(p);
            expect_term(p);
            return alloc_stmt(p, STMT_BREAK, t->span);

        case TOK_KW_CONTINUE:
            ps_advance(p);
            expect_term(p);
            return alloc_stmt(p, STMT_CONTINUE, t->span);

        case TOK_KW_DEFER: {
            ps_advance(p);
            Stmt *s = alloc_stmt(p, STMT_DEFER, t->span);
            if (ps_check(p, TOK_LBRACE)) {
                s->as.defer_stmt.body = parse_block(p);
            } else {
                Expr *ex = ps_parse_expr_bp(p, 0);
                expect_term(p);
                Stmt *es = alloc_stmt(p, STMT_EXPR, t->span);
                es->as.expr_stmt.expr = ex;
                s->as.defer_stmt.body = es;
            }
            return s;
        }

        case TOK_KW_MATCH: {
            ps_advance(p);
            p->allow_struct_lit = false;
            Expr *scrutinee = ps_parse_expr_bp(p, 0);
            p->allow_struct_lit = true;
            ps_expect(p, TOK_LBRACE, 11, "diharapkan '{' pembuka blok match");

            MatchArm *tmp = NULL;
            size_t count = 0, cap = 0;
            ps_skip_terms(p);
            while (!ps_check(p, TOK_RBRACE) && !ps_at_eof(p)) {
                size_t before = p->pos;
                SourceSpan asp = ps_cur(p)->span;
                Pattern pat = parse_pattern(p);
                ps_expect(p, TOK_FAT_ARROW, 10, "diharapkan '=>' pada lengan match");
                if (p->panic) break;
                Stmt *arm_body = NULL;
                Expr *arm_expr = NULL;
                if (ps_check(p, TOK_LBRACE)) {
                    arm_body = parse_block(p);
                    (void)ps_match(p, TOK_COMMA);
                    ps_skip_terms(p);
                } else {
                    arm_expr = ps_parse_expr_bp(p, 0);
                    if (!ps_match(p, TOK_COMMA)) {
                        expect_term(p);
                    } else {
                        ps_skip_terms(p);
                    }
                }
                if (count == cap) {
                    size_t new_cap = cap ? cap * 2u : 4u;
                    MatchArm *grown = (MatchArm *)realloc(tmp, new_cap * sizeof(MatchArm));
                    if (!grown) { free(tmp); return NULL; }
                    tmp = grown;
                    cap = new_cap;
                }
                tmp[count].pattern = pat;
                tmp[count].body = arm_body;
                tmp[count].expr = arm_expr;
                tmp[count].span = asp;
                count++;
                if (p->pos == before) ps_advance(p);
                ps_skip_terms(p);
            }
            ps_expect(p, TOK_RBRACE, 11, "diharapkan '}' penutup blok match");

            Stmt *s = alloc_stmt(p, STMT_MATCH, t->span);
            s->as.match_stmt.scrutinee = scrutinee;
            s->as.match_stmt.arm_count = count;
            if (count > 0) {
                s->as.match_stmt.arms = (MatchArm *)arena_alloc(p->arena, count * sizeof(MatchArm), 8u);
                if (s->as.match_stmt.arms) memcpy(s->as.match_stmt.arms, tmp, count * sizeof(MatchArm));
            }
            free(tmp);
            return s;
        }

        case TOK_KW_FOR: {
            ps_advance(p);
            const Token *vtok = ps_expect(p, TOK_IDENT, 10, "diharapkan nama variabel loop setelah 'for'");
            ps_expect(p, TOK_KW_IN, 10, "diharapkan 'in' pada loop 'for'");
            p->allow_struct_lit = false;
            Expr *first = ps_parse_expr_bp(p, 0);
            bool is_range = false;
            bool inclusive = false;
            Expr *end_expr = NULL;
            if (ps_match(p, TOK_DOT_DOT)) {
                is_range = true;
                inclusive = false;
                end_expr = ps_parse_expr_bp(p, 0);
            } else if (ps_match(p, TOK_DOT_DOT_EQ)) {
                is_range = true;
                inclusive = true;
                end_expr = ps_parse_expr_bp(p, 0);
            }
            p->allow_struct_lit = true;
            Stmt *body = parse_block(p);

            Stmt *s = alloc_stmt(p, STMT_FOR, t->span);
            s->as.for_stmt.var_name = vtok->lexeme;
            s->as.for_stmt.var_span = vtok->span;
            s->as.for_stmt.var_sym_id = -1;
            s->as.for_stmt.is_range = is_range;
            s->as.for_stmt.inclusive = inclusive;
            s->as.for_stmt.start = first;
            s->as.for_stmt.end = end_expr;
            s->as.for_stmt.body = body;
            return s;
        }

        case TOK_KW_ASM: {
            ps_advance(p);
            const Token *lbrace = ps_expect(p, TOK_LBRACE, 11, "diharapkan '{' setelah 'asm'");
            /* Capture raw bytes directly from source_text preserving original assembly formatting. */
            const char *src_base = p->source_text.data;
            size_t body_start = (size_t)lbrace->span.offset + 1u;
            size_t depth = 1u;
            size_t body_end = body_start;
            while (!ps_at_eof(p) && depth > 0) {
                const Token *tk = ps_advance(p);
                if (tk->kind == TOK_LBRACE) depth++;
                else if (tk->kind == TOK_RBRACE) {
                    depth--;
                    if (depth == 0) {
                        body_end = (size_t)tk->span.offset;
                        break;
                    }
                }
            }
            if (depth != 0) {
                ps_err_at(p, 11, lbrace->span, "blok 'asm { ... }' tidak ditutup dengan '}'");
            }
            StrView raw_asm = str_view("", 0);
            if (src_base && body_end >= body_start && body_end <= p->source_text.len) {
                raw_asm = str_view(src_base + body_start, body_end - body_start);
            }
            Stmt *s = alloc_stmt(p, STMT_ASM, t->span);
            s->as.asm_stmt.raw_asm = raw_asm;
            return s;
        }

        default: {
            Expr *lhs = ps_parse_expr_bp(p, 0);
            if (!lhs) return NULL;
            if (ps_is_assign_op(ps_cur(p)->kind)) {
                TokenKind op = ps_advance(p)->kind;
                Expr *val = ps_parse_expr_bp(p, 0);
                expect_term(p);
                Stmt *s = alloc_stmt(p, STMT_ASSIGN, t->span);
                s->as.assign.op = op;
                s->as.assign.target = lhs;
                s->as.assign.value = val;
                s->as.assign.ui_widget_id = -1;
                return s;
            }
            expect_term(p);
            Stmt *s = alloc_stmt(p, STMT_EXPR, t->span);
            s->as.expr_stmt.expr = lhs;
            return s;
        }
    }
}

static Stmt *parse_stmt(Parser *p) {
    if (p->recursion_depth >= CZ_MAX_PARSE_DEPTH) {
        ps_err_at(p, 15, ps_cur(p)->span, "kedalaman nesting statement melebihi batas (256)");
        return NULL;
    }
    p->recursion_depth++;
    Stmt *r = parse_stmt_impl(p);
    p->recursion_depth--;
    return r;
}

static Stmt *parse_block_impl(Parser *p) {
    SourceSpan sp = ps_cur(p)->span;
    ps_expect(p, TOK_LBRACE, 11, "diharapkan '{' pembuka blok");

    Stmt **tmp = NULL;
    size_t count = 0;
    size_t cap = 0;
    uint32_t base_cond = p->cond_depth;

    ps_skip_terms(p);
    while (!ps_at_eof(p)) {
        size_t before = p->pos;
        if (handle_cond_directive(p)) {
            if (p->panic) sync_stmt(p);
            if (p->pos == before && !ps_at_eof(p)) ps_advance(p);
            ps_skip_terms(p);
            continue;
        }
        if (p->cond_depth > base_cond && !is_cond_active(p)) {
            ps_advance(p);
            continue;
        }
        if (ps_check(p, TOK_RBRACE)) break;
        Stmt *st = parse_stmt(p);
        if (st) {
            if (count == cap) {
                size_t new_cap = cap ? cap * 2u : 8u;
                Stmt **grown = (Stmt **)realloc(tmp, new_cap * sizeof(Stmt *));
                if (!grown) { free(tmp); return NULL; }
                tmp = grown;
                cap = new_cap;
            }
            tmp[count++] = st;
        }
        if (p->panic) sync_stmt(p);
        if (p->pos == before && !ps_at_eof(p)) ps_advance(p);
        ps_skip_terms(p);
    }

    if (p->cond_depth > base_cond) {
        ps_err_at(p, 14, ps_cur(p)->span, "direktif #if tidak ditutup dengan #endif");
        p->cond_depth = base_cond;
    }

    ps_expect(p, TOK_RBRACE, 11, "diharapkan '}' penutup blok");

    Stmt *blk = alloc_stmt(p, STMT_BLOCK, sp);
    blk->as.block.count = count;
    if (count > 0) {
        blk->as.block.stmts = (Stmt **)arena_alloc(p->arena, count * sizeof(Stmt *), 8u);
        if (blk->as.block.stmts) {
            memcpy(blk->as.block.stmts, tmp, count * sizeof(Stmt *));
        }
    }
    free(tmp);
    return blk;
}

static Stmt *parse_block(Parser *p) { return ps_parse_block(p); }
Stmt *ps_parse_block(Parser *p) {
    if (p->recursion_depth >= CZ_MAX_PARSE_DEPTH) {
        ps_err_at(p, 15, ps_cur(p)->span, "kedalaman nesting blok melebihi batas (256)");
        return NULL;
    }
    p->recursion_depth++;
    Stmt *r = parse_block_impl(p);
    p->recursion_depth--;
    return r;
}

static bool parse_params(Parser *p, Param **out_params, size_t *out_count) {
    ps_expect(p, TOK_LPAREN, 11, "diharapkan '(' daftar parameter");
    Param *tmp = NULL;
    size_t count = 0;
    size_t cap = 0;

    if (!ps_check(p, TOK_RPAREN)) {
        for (;;) {
            if (ps_at_eof(p)) {
                ps_err_at(p, 11, ps_cur(p)->span, "diharapkan ')' penutup daftar parameter");
                break;
            }
            const Token *pname = ps_expect(p, TOK_IDENT, 10, "diharapkan nama parameter");
            ps_expect(p, TOK_COLON, 11, "diharapkan ':' setelah nama parameter");
            TypeRef *ptype = ps_parse_type(p);

            Param param;
            param.name = pname->lexeme;
            param.type_ann = ptype;
            param.span = pname->span;
            param.sym_id = -1;

            if (count == cap) {
                size_t new_cap = cap ? cap * 2u : 4u;
                Param *grown = (Param *)realloc(tmp, new_cap * sizeof(Param));
                if (!grown) { free(tmp); return false; }
                tmp = grown;
                cap = new_cap;
            }
            tmp[count++] = param;

            if (ps_match(p, TOK_COMMA)) {
                if (ps_check(p, TOK_RPAREN)) break;
                continue;
            }
            break;
        }
    }
    ps_expect(p, TOK_RPAREN, 11, "diharapkan ')' penutup daftar parameter");

    *out_count = count;
    *out_params = NULL;
    if (count > 0) {
        *out_params = (Param *)arena_alloc(p->arena, count * sizeof(Param), 8u);
        if (*out_params) {
            memcpy(*out_params, tmp, count * sizeof(Param));
        }
    }
    free(tmp);
    return !p->panic;
}

static bool parse_type_params(Parser *p, StrView **out_tp, size_t *out_cnt) {
    *out_tp = NULL;
    *out_cnt = 0;
    if (!ps_match(p, TOK_LT)) return true;
    StrView *tmp_tp = NULL;
    size_t tc = 0, tcap = 0;
    while (!ps_check(p, TOK_GT) && !ps_at_eof(p)) {
        const Token *tp = ps_expect(p, TOK_IDENT, 10, "diharapkan nama type parameter");
        if (tc == tcap) {
            size_t nc = tcap ? tcap * 2u : 4u;
            StrView *g = (StrView *)realloc(tmp_tp, nc * sizeof(StrView));
            if (g) { tmp_tp = g; tcap = nc; }
        }
        if (tc < tcap) tmp_tp[tc++] = tp->lexeme;
        if (!ps_match(p, TOK_COMMA)) break;
    }
    ps_expect(p, TOK_GT, 11, "diharapkan '>' penutup parameter generik");
    if (tc > 0) {
        *out_tp = (StrView *)arena_alloc(p->arena, tc * sizeof(StrView), 8u);
        if (*out_tp) memcpy(*out_tp, tmp_tp, tc * sizeof(StrView));
        *out_cnt = tc;
    }
    free(tmp_tp);
    return !p->panic;
}

static Decl *parse_struct_decl(Parser *p, bool is_packed, SourceSpan sp) {
    ps_expect(p, TOK_KW_STRUCT, 10, "diharapkan 'struct'");
    const Token *name = ps_expect(p, TOK_IDENT, 10, "diharapkan nama struct");
    StrView *tparams = NULL;
    size_t tparam_count = 0;
    parse_type_params(p, &tparams, &tparam_count);
    ps_expect(p, TOK_LBRACE, 11, "diharapkan '{' pembuka struct");

    StructFieldDecl *tmp = NULL;
    size_t count = 0;
    size_t cap = 0;

    ps_skip_terms(p);
    while (!ps_check(p, TOK_RBRACE) && !ps_at_eof(p)) {
        const Token *fname = ps_expect(p, TOK_IDENT, 10, "diharapkan nama field struct");
        ps_expect(p, TOK_COLON, 11, "diharapkan ':' setelah nama field");
        if (p->panic) break;
        TypeRef *ftype = ps_parse_type(p);

        StructFieldDecl fd;
        fd.name = fname->lexeme;
        fd.type_ann = ftype;
        fd.span = fname->span;

        if (count == cap) {
            size_t new_cap = cap ? cap * 2u : 4u;
            StructFieldDecl *grown = (StructFieldDecl *)realloc(tmp, new_cap * sizeof(StructFieldDecl));
            if (!grown) { free(tmp); return NULL; }
            tmp = grown;
            cap = new_cap;
        }
        tmp[count++] = fd;

        if (ps_match(p, TOK_COMMA)) {
            ps_skip_terms(p);
            continue;
        }
        if (ps_check(p, TOK_TERM) || ps_check(p, TOK_SEMI)) {
            ps_skip_terms(p);
            continue;
        }
        if (!ps_check(p, TOK_RBRACE)) {
            ps_err_at(p, 11, ps_cur(p)->span, "diharapkan ',' atau akhir baris antar field struct");
            break;
        }
    }
    ps_expect(p, TOK_RBRACE, 11, "diharapkan '}' penutup struct");

    Decl *d = alloc_decl(p, DECL_STRUCT, sp);
    d->name = name->lexeme;
    d->as.struct_decl.is_packed = is_packed;
    d->as.struct_decl.type_params = tparams;
    d->as.struct_decl.type_param_count = tparam_count;
    d->as.struct_decl.field_count = count;
    if (count > 0) {
        d->as.struct_decl.fields = (StructFieldDecl *)arena_alloc(p->arena, count * sizeof(StructFieldDecl), 8u);
        if (d->as.struct_decl.fields) {
            memcpy(d->as.struct_decl.fields, tmp, count * sizeof(StructFieldDecl));
        }
    }
    free(tmp);
    return d;
}

static Decl *parse_enum_decl(Parser *p, SourceSpan sp) {
    ps_expect(p, TOK_KW_ENUM, 10, "diharapkan 'enum'");
    const Token *name = ps_expect(p, TOK_IDENT, 10, "diharapkan nama enum");
    ps_expect(p, TOK_LBRACE, 11, "diharapkan '{' pembuka enum");

    EnumVariantDecl *tmp = NULL;
    size_t count = 0, cap = 0;

    ps_skip_terms(p);
    while (!ps_check(p, TOK_RBRACE) && !ps_at_eof(p)) {
        const Token *vname = ps_expect(p, TOK_IDENT, 10, "diharapkan nama varian enum");
        if (p->panic) break;
        EnumVariantDecl vd;
        memset(&vd, 0, sizeof(vd));
        vd.name = vname->lexeme;
        vd.span = vname->span;

        if (ps_match(p, TOK_LPAREN)) {
            TypeRef **ptmp = NULL;
            size_t pc = 0, pcap = 0;
            if (!ps_check(p, TOK_RPAREN)) {
                for (;;) {
                    TypeRef *pt = ps_parse_type(p);
                    if (pc == pcap) {
                        size_t new_cap = pcap ? pcap * 2u : 2u;
                        TypeRef **grown = (TypeRef **)realloc(ptmp, new_cap * sizeof(TypeRef *));
                        if (!grown) { free(ptmp); break; }
                        ptmp = grown;
                        pcap = new_cap;
                    }
                    ptmp[pc++] = pt;
                    if (ps_match(p, TOK_COMMA)) {
                        if (ps_check(p, TOK_RPAREN)) break;
                        continue;
                    }
                    break;
                }
            }
            ps_expect(p, TOK_RPAREN, 11, "diharapkan ')' penutup payload varian enum");
            vd.payload_count = pc;
            if (pc > 0) {
                vd.payload_types = (TypeRef **)arena_alloc(p->arena, pc * sizeof(TypeRef *), 8u);
                if (vd.payload_types) memcpy(vd.payload_types, ptmp, pc * sizeof(TypeRef *));
            }
            free(ptmp);
        }

        if (count == cap) {
            size_t new_cap = cap ? cap * 2u : 4u;
            EnumVariantDecl *grown = (EnumVariantDecl *)realloc(tmp, new_cap * sizeof(EnumVariantDecl));
            if (!grown) { free(tmp); return NULL; }
            tmp = grown;
            cap = new_cap;
        }
        tmp[count++] = vd;

        if (ps_match(p, TOK_COMMA)) { ps_skip_terms(p); continue; }
        if (ps_check(p, TOK_TERM) || ps_check(p, TOK_SEMI)) { ps_skip_terms(p); continue; }
        if (!ps_check(p, TOK_RBRACE)) {
            ps_err_at(p, 11, ps_cur(p)->span, "diharapkan ',' atau akhir baris antar varian enum");
            break;
        }
    }
    ps_expect(p, TOK_RBRACE, 11, "diharapkan '}' penutup enum");

    Decl *d = alloc_decl(p, DECL_ENUM, sp);
    d->name = name->lexeme;
    d->as.enum_decl.variant_count = count;
    if (count > 0) {
        d->as.enum_decl.variants = (EnumVariantDecl *)arena_alloc(p->arena, count * sizeof(EnumVariantDecl), 8u);
        if (d->as.enum_decl.variants) memcpy(d->as.enum_decl.variants, tmp, count * sizeof(EnumVariantDecl));
    }
    free(tmp);
    return d;
}

static Decl *parse_top_decl(Parser *p) {
    const Token *t = ps_cur(p);
    switch (t->kind) {
        case TOK_KW_CONST: {
            ps_advance(p);
            const Token *name = ps_expect(p, TOK_IDENT, 10, "diharapkan nama konstanta");
            TypeRef *type_ann = NULL;
            if (ps_match(p, TOK_COLON)) type_ann = ps_parse_type(p);
            ps_expect(p, TOK_ASSIGN, 10, "diharapkan '=' pada deklarasi const");
            Expr *init = ps_parse_expr_bp(p, 0);
            expect_term(p);

            Decl *d = alloc_decl(p, DECL_CONST, t->span);
            d->name = name->lexeme;
            d->as.const_decl.type_ann = type_ann;
            d->as.const_decl.init = init;
            return d;
        }

        case TOK_KW_EXTERN: {
            ps_advance(p);
            const Token *lib = ps_expect(p, TOK_STRING, 10, "diharapkan nama library string setelah 'extern'");
            StrView lib_name = (lib->kind == TOK_STRING) ? ps_decode_string_literal(p, lib->lexeme) : str_view("", 0);
            ps_expect(p, TOK_KW_FN, 10, "diharapkan 'fn' pada deklarasi extern");
            const Token *name = ps_expect(p, TOK_IDENT, 10, "diharapkan nama fungsi extern");
            Param *params = NULL;
            size_t param_count = 0;
            parse_params(p, &params, &param_count);
            TypeRef *ret_type = NULL;
            if (ps_match(p, TOK_ARROW)) ret_type = ps_parse_type(p);
            expect_term(p);

            Decl *d = alloc_decl(p, DECL_EXTERN_FN, t->span);
            d->name = name->lexeme;
            d->as.extern_fn.lib_name = lib_name;
            d->as.extern_fn.params = params;
            d->as.extern_fn.param_count = param_count;
            d->as.extern_fn.ret_type = ret_type;
            return d;
        }

        case TOK_KW_ASYNC:
        case TOK_KW_FN: {
            bool is_async = (t->kind == TOK_KW_ASYNC);
            ps_advance(p);
            if (is_async) ps_expect(p, TOK_KW_FN, 10, "diharapkan 'fn' setelah 'async'");
            const Token *name = ps_expect(p, TOK_IDENT, 10, "diharapkan nama fungsi");
            StrView *tparams = NULL;
            size_t tparam_count = 0;
            parse_type_params(p, &tparams, &tparam_count);
            Param *params = NULL;
            size_t param_count = 0;
            parse_params(p, &params, &param_count);
            TypeRef *ret_type = NULL;
            if (ps_match(p, TOK_ARROW)) ret_type = ps_parse_type(p);
            Stmt *body = parse_block(p);

            Decl *d = alloc_decl(p, DECL_FN, t->span);
            d->name = name->lexeme;
            d->as.fn_decl.params = params;
            d->as.fn_decl.param_count = param_count;
            d->as.fn_decl.ret_type = ret_type;
            d->as.fn_decl.body = body;
            d->as.fn_decl.is_async = is_async;
            d->as.fn_decl.type_params = tparams;
            d->as.fn_decl.type_param_count = tparam_count;
            return d;
        }

        case TOK_KW_TRAIT: {
            ps_advance(p);
            const Token *tname = ps_expect(p, TOK_IDENT, 10, "diharapkan nama trait");
            ps_expect(p, TOK_LBRACE, 11, "diharapkan '{' pembuka trait");
            StrView *mnames = NULL;
            size_t mc = 0, mcap = 0;
            ps_skip_terms(p);
            while (!ps_check(p, TOK_RBRACE) && !ps_at_eof(p)) {
                size_t before = p->pos;
                ps_expect(p, TOK_KW_FN, 10, "diharapkan deklarasi 'fn' di dalam trait");
                if (p->panic) break;
                const Token *mn = ps_expect(p, TOK_IDENT, 10, "diharapkan nama metode trait");
                Param *dp = NULL; size_t dpc = 0;
                parse_params(p, &dp, &dpc);
                if (ps_match(p, TOK_ARROW)) (void)ps_parse_type(p);
                if (mc == mcap) {
                    size_t nc = mcap ? mcap * 2u : 4u;
                    StrView *g = (StrView *)realloc(mnames, nc * sizeof(StrView));
                    if (g) { mnames = g; mcap = nc; }
                }
                if (mc < mcap) mnames[mc++] = mn->lexeme;
                if (p->pos == before && !ps_at_eof(p)) ps_advance(p);
                ps_skip_terms(p);
            }
            ps_expect(p, TOK_RBRACE, 11, "diharapkan '}' penutup trait");
            Decl *d = alloc_decl(p, DECL_TRAIT, t->span);
            d->name = tname->lexeme;
            if (mc > 0) {
                d->as.trait_decl.method_names = (StrView *)arena_alloc(p->arena, mc * sizeof(StrView), 8u);
                if (d->as.trait_decl.method_names) memcpy(d->as.trait_decl.method_names, mnames, mc * sizeof(StrView));
                d->as.trait_decl.method_count = mc;
            }
            free(mnames);
            return d;
        }

        case TOK_KW_IMPL: {
            ps_advance(p);
            const Token *first = ps_expect(p, TOK_IDENT, 10, "diharapkan nama trait atau tipe setelah 'impl'");
            StrView trait_name = str_view("", 0);
            StrView target_name = first->lexeme;
            if (ps_match(p, TOK_KW_FOR)) {
                trait_name = first->lexeme;
                const Token *tn = ps_expect(p, TOK_IDENT, 10, "diharapkan nama tipe target setelah 'for'");
                target_name = tn->lexeme;
            }
            ps_expect(p, TOK_LBRACE, 11, "diharapkan '{' pembuka impl");
            Decl **methods = NULL;
            size_t mc = 0, mcap = 0;
            ps_skip_terms(p);
            while (!ps_check(p, TOK_RBRACE) && !ps_at_eof(p)) {
                size_t before = p->pos;
                Decl *md = parse_top_decl(p);
                if (md) {
                    if (mc == mcap) {
                        size_t nc = mcap ? mcap * 2u : 4u;
                        Decl **g = (Decl **)realloc(methods, nc * sizeof(Decl *));
                        if (g) { methods = g; mcap = nc; }
                    }
                    if (mc < mcap) methods[mc++] = md;
                }
                if (p->panic) break;
                if (p->pos == before && !ps_at_eof(p)) ps_advance(p);
                ps_skip_terms(p);
            }
            ps_expect(p, TOK_RBRACE, 11, "diharapkan '}' penutup impl");
            Decl *d = alloc_decl(p, DECL_IMPL, t->span);
            d->name = target_name;
            d->as.impl_decl.trait_name = trait_name;
            d->as.impl_decl.target_name = target_name;
            if (mc > 0) {
                d->as.impl_decl.methods = (Decl **)arena_alloc(p->arena, mc * sizeof(Decl *), 8u);
                if (d->as.impl_decl.methods) memcpy(d->as.impl_decl.methods, methods, mc * sizeof(Decl *));
                d->as.impl_decl.method_count = mc;
            }
            free(methods);
            return d;
        }

        case TOK_KW_PACKED:
            ps_advance(p);
            return parse_struct_decl(p, true, t->span);

        case TOK_KW_STRUCT:
            return parse_struct_decl(p, false, t->span);

        case TOK_KW_ENUM:
            return parse_enum_decl(p, t->span);

        case TOK_KW_USE: {
            ps_advance(p);
            Decl *d = alloc_decl(p, DECL_USE, t->span);
            if (ps_match(p, TOK_KW_UI)) {
                const Token *ptok = ps_expect(p, TOK_STRING, 10, "diharapkan path string *.czi setelah 'use ui'");
                d->as.use_decl.is_ui = true;
                d->as.use_decl.ui_path = (ptok->kind == TOK_STRING) ? ps_decode_string_literal(p, ptok->lexeme) : str_view("", 0);
                d->name = d->as.use_decl.ui_path;
                expect_term(p);
                return d;
            }
            StrBuf mp;
            strbuf_init(&mp);
            const Token *seg = ps_expect(p, TOK_IDENT, 10, "diharapkan nama modul setelah 'use'");
            strbuf_push_view(&mp, seg->lexeme);
            StrView last_seg = seg->lexeme;
            while (ps_match(p, TOK_DOT)) {
                const Token *next_seg = ps_check(p, TOK_KW_UI)
                    ? ps_advance(p)
                    : ps_expect(p, TOK_IDENT, 10, "diharapkan segmen modul setelah '.'");
                strbuf_push_char(&mp, '.');
                strbuf_push_view(&mp, next_seg->lexeme);
                last_seg = next_seg->lexeme;
            }
            StrView alias = last_seg;
            if (ps_match(p, TOK_KW_AS)) {
                const Token *atok = ps_expect(p, TOK_IDENT, 10, "diharapkan nama alias setelah 'as'");
                alias = atok->lexeme;
            }
            expect_term(p);
            char *mp_copy = arena_cstrdup(p->arena, mp.data ? mp.data : "", mp.len);
            d->as.use_decl.is_ui = false;
            d->as.use_decl.mod_path = str_view(mp_copy ? mp_copy : "", mp.len);
            d->as.use_decl.alias = alias;
            d->name = alias;
            strbuf_destroy(&mp);
            return d;
        }

        case TOK_KW_STATE:
        parse_state_decl: {
            ps_advance(p);
            const Token *name = ps_expect(p, TOK_IDENT, 10, "diharapkan nama variabel 'state'");
            TypeRef *type_ann = NULL;
            if (ps_match(p, TOK_COLON)) type_ann = ps_parse_type(p);
            ps_expect(p, TOK_ASSIGN, 10, "diharapkan '=' pada deklarasi 'state'");
            Expr *init = ps_parse_expr_bp(p, 0);
            expect_term(p);
            Decl *d = alloc_decl(p, DECL_STATE, t->span);
            d->name = name->lexeme;
            d->as.state_decl.type_ann = type_ann;
            d->as.state_decl.init = init;
            return d;
        }

        case TOK_KW_ON: {
            ps_advance(p);
            const Token *seg1 = ps_expect(p, TOK_IDENT, 10, "diharapkan nama window setelah 'on'");
            ps_expect(p, TOK_DOT, 10, "diharapkan '.' setelah nama window pada 'on'");
            const Token *seg2 = ps_expect(p, TOK_IDENT, 10, "diharapkan nama id kontrol atau event");
            StrView widget_id = str_view("", 0);
            StrView event_name = seg2->lexeme;
            if (ps_match(p, TOK_DOT)) {
                const Token *seg3 = ps_expect(p, TOK_IDENT, 10, "diharapkan nama event setelah '.'");
                widget_id = seg2->lexeme;
                event_name = seg3->lexeme;
            }
            Stmt *body = parse_block(p);
            Decl *d = alloc_decl(p, DECL_EVENT, t->span);
            d->name = event_name;
            d->as.event_decl.window_name = seg1->lexeme;
            d->as.event_decl.widget_id = widget_id;
            d->as.event_decl.event_name = event_name;
            d->as.event_decl.resolved_widget_id = -1;
            d->as.event_decl.body = body;
            return d;
        }

        default:
            if (t->kind == TOK_IDENT && str_eq_cstr(t->lexeme, "state") &&
                ps_peek(p, 1)->kind == TOK_IDENT) {
                goto parse_state_decl;
            }
            ps_err_at(p, 10, t->span, "deklarasi tingkat atas tidak dikenal");
            ps_advance(p);
            return NULL;
    }
}

bool parse_program_for_target(
    const TokenVec *tokens,
    StrView source_text,
    TargetInfo target,
    Arena *arena,
    DiagList *diags,
    Program *out_program
) {
    Parser p;
    memset(&p, 0, sizeof(p));
    p.tokens = tokens;
    p.source_text = source_text;
    p.target = target;
    p.arena = arena;
    p.diags = diags;
    p.allow_struct_lit = true;

    Decl **tmp = NULL;
    size_t count = 0;
    size_t cap = 0;
    size_t initial_errors = diags ? diags->error_count : 0;

    ps_skip_terms(&p);
    while (!ps_at_eof(&p)) {
        size_t before_pos = p.pos;
        if (handle_cond_directive(&p)) {
            if (p.panic) sync_top(&p);
            ps_skip_terms(&p);
            if (p.pos == before_pos && !ps_at_eof(&p)) ps_advance(&p);
            continue;
        }
        if (!is_cond_active(&p)) {
            ps_advance(&p);
            continue;
        }
        Decl *d = parse_top_decl(&p);
        if (d) {
            if (count == cap) {
                size_t new_cap = cap ? cap * 2u : 16u;
                Decl **grown = (Decl **)realloc(tmp, new_cap * sizeof(Decl *));
                if (!grown) { free(tmp); return false; }
                tmp = grown;
                cap = new_cap;
            }
            tmp[count++] = d;
        }
        if (p.panic) sync_top(&p);
        ps_skip_terms(&p);
        if (p.pos == before_pos && !ps_at_eof(&p)) ps_advance(&p);
    }

    if (p.cond_depth != 0) {
        SourceSpan sp = ps_cur(&p)->span;
        diag_error(diags, 14, sp, source_text, "direktif #if tidak ditutup dengan #endif");
    }

    out_program->arena = arena;
    out_program->decl_count = count;
    out_program->decls = NULL;
    if (count > 0) {
        out_program->decls = (Decl **)arena_alloc(arena, count * sizeof(Decl *), 8u);
        if (out_program->decls) {
            memcpy(out_program->decls, tmp, count * sizeof(Decl *));
        }
    }
    free(tmp);

    return !diags || diags->error_count == initial_errors;
}

bool parse_program(
    const TokenVec *tokens,
    StrView source_text,
    Arena *arena,
    DiagList *diags,
    Program *out_program
) {
    TargetInfo def = { "windows", "x86_64" };
    return parse_program_for_target(tokens, source_text, def, arena, diags, out_program);
}
