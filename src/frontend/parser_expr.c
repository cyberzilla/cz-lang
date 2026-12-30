#include "parser_internal.h"

#include <stdlib.h>
#include <string.h>

static Expr *parse_struct_lit(Parser *p, StrView type_name, SourceSpan sp) {
    ps_advance(p); /* '{' */
    StructInitItem *tmp = NULL;
    size_t count = 0;
    size_t cap = 0;

    ps_skip_terms(p);
    while (!ps_check(p, TOK_RBRACE) && !ps_at_eof(p)) {
        size_t before = p->pos;
        const Token *fname = ps_expect(p, TOK_IDENT, 10, "diharapkan nama field pada struct literal");
        if (p->panic) break;
        ps_expect(p, TOK_COLON, 11, "diharapkan ':' setelah nama field");
        bool prev_allow = p->allow_struct_lit;
        p->allow_struct_lit = true;
        Expr *val = ps_parse_expr_bp(p, 0);
        p->allow_struct_lit = prev_allow;

        StructInitItem item;
        item.name = fname->lexeme;
        item.value = val;
        item.span = fname->span;

        if (count == cap) {
            size_t new_cap = cap ? cap * 2u : 4u;
            StructInitItem *grown = (StructInitItem *)realloc(tmp, new_cap * sizeof(StructInitItem));
            if (!grown) { free(tmp); return NULL; }
            tmp = grown;
            cap = new_cap;
        }
        tmp[count++] = item;

        if (ps_match(p, TOK_COMMA)) {
            ps_skip_terms(p);
            continue;
        }
        ps_skip_terms(p);
        if (p->pos == before) ps_advance(p);
        break;
    }
    ps_expect(p, TOK_RBRACE, 11, "diharapkan '}' penutup struct literal");

    Expr *e = ps_alloc_expr(p, EXPR_STRUCT_LIT, sp);
    e->as.struct_lit.type_name = type_name;
    e->as.struct_lit.item_count = count;
    if (count > 0) {
        e->as.struct_lit.items = (StructInitItem *)arena_alloc(p->arena, count * sizeof(StructInitItem), 8u);
        if (e->as.struct_lit.items) {
            memcpy(e->as.struct_lit.items, tmp, count * sizeof(StructInitItem));
        }
    }
    free(tmp);
    return e;
}

static void push_interp_text(Parser *p, InterpPart **arr, size_t *count, size_t *cap, const char *data, size_t len) {
    if (len == 0) return;
    if (*count == *cap) {
        size_t new_cap = *cap ? *cap * 2u : 4u;
        InterpPart *grown = (InterpPart *)realloc(*arr, new_cap * sizeof(InterpPart));
        if (!grown) return;
        *arr = grown;
        *cap = new_cap;
    }
    char *copy = arena_cstrdup(p->arena, data, len);
    (*arr)[*count].is_expr = false;
    (*arr)[*count].text = str_view(copy ? copy : "", len);
    (*arr)[*count].expr = NULL;
    (*count)++;
}

static Expr *parse_interp_string(Parser *p, const Token *tok) {
    StrView lexeme = tok->lexeme;
    if (lexeme.len < 2u) {
        Expr *e = ps_alloc_expr(p, EXPR_STRING, tok->span);
        e->as.str_lit.value = str_view("", 0);
        return e;
    }
    const char *s = lexeme.data + 1u;
    size_t len = lexeme.len - 2u;

    InterpPart *tmp = NULL;
    size_t count = 0, cap = 0;
    StrBuf lit;
    strbuf_init(&lit);

    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '\\' && i + 1u < len) {
            i++;
            switch (s[i]) {
                case 'n':  strbuf_push_char(&lit, '\n'); break;
                case 'r':  strbuf_push_char(&lit, '\r'); break;
                case 't':  strbuf_push_char(&lit, '\t'); break;
                case '\\': strbuf_push_char(&lit, '\\'); break;
                case '"':  strbuf_push_char(&lit, '"'); break;
                case '\'': strbuf_push_char(&lit, '\''); break;
                case '0':  strbuf_push_char(&lit, '\0'); break;
                case '{':  strbuf_push_char(&lit, '{'); break;
                case '}':  strbuf_push_char(&lit, '}'); break;
                case 'x':
                    if (i + 2u < len) {
                        uint8_t byte = (uint8_t)((ps_hex_digit(s[i + 1u]) << 4) | ps_hex_digit(s[i + 2u]));
                        strbuf_push_char(&lit, (char)byte);
                        i += 2u;
                    }
                    break;
                case 'u':
                    if (i + 1u < len && s[i + 1u] == '{') {
                        i += 2u;
                        uint32_t cp = 0;
                        while (i < len && s[i] != '}') {
                            cp = (cp << 4u) | (uint32_t)ps_hex_digit(s[i]);
                            i++;
                        }
                        ps_append_utf8(&lit, cp);
                    }
                    break;
                default:
                    strbuf_push_char(&lit, s[i]);
                    break;
            }
        } else if (c == '{' && i + 1u < len && s[i + 1u] == '{') {
            strbuf_push_char(&lit, '{');
            i++;
        } else if (c == '}' && i + 1u < len && s[i + 1u] == '}') {
            strbuf_push_char(&lit, '}');
            i++;
        } else if (c == '{') {
            if (lit.len > 0) {
                push_interp_text(p, &tmp, &count, &cap, lit.data, lit.len);
                strbuf_clear(&lit);
            }
            size_t expr_start = i + 1u;
            size_t depth = 1u;
            size_t j = expr_start;
            while (j < len && depth > 0) {
                if (s[j] == '"') {
                    j++;
                    while (j < len && s[j] != '"') {
                        if (s[j] == '\\' && j + 1u < len) j++;
                        j++;
                    }
                } else if (s[j] == '{') {
                    depth++;
                } else if (s[j] == '}') {
                    depth--;
                    if (depth == 0) break;
                }
                j++;
            }
            if (depth != 0 || j == expr_start) {
                ps_err_at(p, 12, tok->span, "ekspresi interpolasi '{...}' tidak valid atau tidak ditutup");
                break;
            }
            StrView sub_src = str_view(s + expr_start, j - expr_start);
            Lexer sub_lex;
            TokenVec sub_toks;
            lexer_init(&sub_lex, tok->span.file, sub_src, LEX_MODE_CZ, p->diags);
            if (lexer_tokenize_all(&sub_lex, &sub_toks)) {
                Parser sub_p;
                memset(&sub_p, 0, sizeof(sub_p));
                sub_p.tokens = &sub_toks;
                sub_p.source_text = sub_src;
                sub_p.target = p->target;
                sub_p.arena = p->arena;
                sub_p.diags = p->diags;
                sub_p.allow_struct_lit = true;
                Expr *sub_expr = ps_parse_expr_bp(&sub_p, 0);
                if (!ps_at_eof(&sub_p) && !sub_p.panic) {
                    ps_err_at(p, 12, tok->span, "token berlebih di dalam interpolasi string '{...}'");
                }
                if (sub_expr) {
                    sub_expr->span = tok->span;
                    if (count == cap) {
                        size_t new_cap = cap ? cap * 2u : 4u;
                        InterpPart *grown = (InterpPart *)realloc(tmp, new_cap * sizeof(InterpPart));
                        if (grown) { tmp = grown; cap = new_cap; }
                    }
                    if (count < cap) {
                        tmp[count].is_expr = true;
                        tmp[count].text = str_view("", 0);
                        tmp[count].expr = sub_expr;
                        count++;
                    }
                }
                token_vec_destroy(&sub_toks);
            }
            i = j;
        } else {
            strbuf_push_char(&lit, c);
        }
    }

    if (lit.len > 0) {
        push_interp_text(p, &tmp, &count, &cap, lit.data, lit.len);
    }
    strbuf_destroy(&lit);

    Expr *e = ps_alloc_expr(p, EXPR_INTERP, tok->span);
    e->as.interp.parts = NULL;
    e->as.interp.part_count = count;
    if (count > 0) {
        e->as.interp.parts = (InterpPart *)arena_alloc(p->arena, count * sizeof(InterpPart), 8u);
        if (e->as.interp.parts) memcpy(e->as.interp.parts, tmp, count * sizeof(InterpPart));
    }
    free(tmp);
    return e;
}

static void try_parse_type_args(Parser *p, bool allow_lbrace, TypeRef ***out_args, size_t *out_cnt) {
    *out_args = NULL;
    *out_cnt = 0;
    if (!ps_check(p, TOK_LT)) return;
    size_t saved = p->pos;
    size_t saved_errs = p->diags ? p->diags->error_count : 0;
    size_t saved_cnt  = p->diags ? p->diags->count : 0;
    bool saved_panic  = p->panic;
    ps_advance(p); /* '<' */
    TypeRef **tmp_ta = NULL;
    size_t tc = 0, tcap = 0;
    bool ok_ta = true;
    while (!ps_check(p, TOK_GT) && !ps_at_eof(p)) {
        size_t before = p->pos;
        TypeRef *tr = ps_parse_type(p);
        if (!tr || p->pos == before || (p->diags && p->diags->error_count > saved_errs)) {
            ok_ta = false; break;
        }
        if (tc == tcap) {
            size_t nc = tcap ? tcap * 2u : 4u;
            TypeRef **g = (TypeRef **)realloc(tmp_ta, nc * sizeof(TypeRef *));
            if (g) { tmp_ta = g; tcap = nc; }
        }
        if (tc < tcap) tmp_ta[tc++] = tr;
        if (!ps_match(p, TOK_COMMA)) break;
    }
    if (ok_ta && tc > 0 && ps_match(p, TOK_GT) &&
        (ps_check(p, TOK_LPAREN) || (allow_lbrace && ps_check(p, TOK_LBRACE)))) {
        TypeRef **targs = (TypeRef **)arena_alloc(p->arena, tc * sizeof(TypeRef *), 8u);
        if (targs) memcpy(targs, tmp_ta, tc * sizeof(TypeRef *));
        *out_args = targs;
        *out_cnt = tc;
    } else {
        p->pos = saved;
        p->panic = saved_panic;
        if (p->diags) {
            p->diags->error_count = saved_errs;
            p->diags->count = saved_cnt;
        }
    }
    free(tmp_ta);
}

static Expr *parse_primary(Parser *p) {
    const Token *t = ps_cur(p);
    switch (t->kind) {
        case TOK_INT: {
            ps_advance(p);
            Expr *e = ps_alloc_expr(p, EXPR_INT, t->span);
            e->as.int_lit.raw = t->lexeme;
            return e;
        }
        case TOK_FLOAT: {
            ps_advance(p);
            Expr *e = ps_alloc_expr(p, EXPR_FLOAT, t->span);
            e->as.float_lit.raw = t->lexeme;
            return e;
        }
        case TOK_STRING: {
            ps_advance(p);
            if (t->has_interp) {
                return parse_interp_string(p, t);
            }
            Expr *e = ps_alloc_expr(p, EXPR_STRING, t->span);
            e->as.str_lit.value = ps_decode_string_literal(p, t->lexeme);
            e->as.str_lit.has_interp = false;
            return e;
        }
        case TOK_CHAR: {
            ps_advance(p);
            Expr *e = ps_alloc_expr(p, EXPR_CHAR, t->span);
            e->as.char_lit.codepoint = ps_decode_char_literal(t->lexeme);
            return e;
        }
        case TOK_KW_TRUE:
        case TOK_KW_FALSE: {
            ps_advance(p);
            Expr *e = ps_alloc_expr(p, EXPR_BOOL, t->span);
            e->as.bool_lit.value = (t->kind == TOK_KW_TRUE);
            return e;
        }
        case TOK_KW_NULL: {
            ps_advance(p);
            return ps_alloc_expr(p, EXPR_NULL, t->span);
        }
        case TOK_IDENT: {
            ps_advance(p);
            if (p->allow_struct_lit && ps_check(p, TOK_LBRACE)) {
                return parse_struct_lit(p, t->lexeme, t->span);
            }
            TypeRef **targs = NULL;
            size_t targ_count = 0;
            /* Parse explicit generic type arguments: `id<i32>(x)` or `Box<i64> { ... }` */
            try_parse_type_args(p, p->allow_struct_lit, &targs, &targ_count);
            if (targ_count > 0 && p->allow_struct_lit && ps_check(p, TOK_LBRACE)) {
                Expr *sl = parse_struct_lit(p, t->lexeme, t->span);
                if (sl) {
                    sl->as.struct_lit.type_args = targs;
                    sl->as.struct_lit.type_arg_count = targ_count;
                }
                return sl;
            }
            Expr *e = ps_alloc_expr(p, EXPR_IDENT, t->span);
            e->as.ident.name = t->lexeme;
            e->as.ident.type_args = targs;
            e->as.ident.type_arg_count = targ_count;
            return e;
        }
        case TOK_KW_AWAIT: {
            ps_advance(p);
            Expr *inner = ps_parse_expr_bp(p, 11);
            Expr *e = ps_alloc_expr(p, EXPR_AWAIT, t->span);
            e->as.unary.op = TOK_KW_AWAIT;
            e->as.unary.operand = inner;
            return e;
        }
        case TOK_KW_SIZEOF: {
            ps_advance(p);
            ps_expect(p, TOK_LPAREN, 11, "diharapkan '(' setelah 'sizeof'");
            TypeRef *target = ps_parse_type(p);
            ps_expect(p, TOK_RPAREN, 11, "diharapkan ')' setelah tipe 'sizeof'");
            Expr *e = ps_alloc_expr(p, EXPR_SIZEOF, t->span);
            e->as.sizeof_expr.target = target;
            return e;
        }
        case TOK_LBRACKET: {
            SourceSpan sp = t->span;
            ps_advance(p);
            if (ps_check(p, TOK_RBRACKET)) {
                ps_err_at(p, 12, t->span, "array literal tidak boleh kosong");
                ps_advance(p);
                return NULL;
            }
            bool prev_allow = p->allow_struct_lit;
            p->allow_struct_lit = true;
            Expr *first = ps_parse_expr_bp(p, 0);
            if (ps_match(p, TOK_SEMI)) {
                const Token *cnt_tok = ps_expect(p, TOK_INT, 12, "diharapkan jumlah elemen integer setelah ';'");
                ps_expect(p, TOK_RBRACKET, 11, "diharapkan ']' penutup array literal");
                p->allow_struct_lit = prev_allow;
                uint64_t rcnt = 0;
                if (cnt_tok) {
                    for (size_t ci = 0; ci < cnt_tok->lexeme.len; ci++) {
                        char ch = cnt_tok->lexeme.data[ci];
                        if (ch == '_') continue;
                        if (ch >= '0' && ch <= '9') rcnt = rcnt * 10u + (uint64_t)(ch - '0');
                        else { ps_err_at(p, 12, cnt_tok->span, "jumlah elemen array harus desimal"); break; }
                    }
                }
                Expr *e = ps_alloc_expr(p, EXPR_ARRAY_LIT, sp);
                e->as.array_lit.is_repeat = true;
                e->as.array_lit.repeat_count = (uint32_t)rcnt;
                e->as.array_lit.elem_count = first ? 1u : 0u;
                if (first) {
                    e->as.array_lit.elems = (Expr **)arena_alloc(p->arena, sizeof(Expr *), 8u);
                    if (e->as.array_lit.elems) e->as.array_lit.elems[0] = first;
                }
                return e;
            }
            Expr **tmp = NULL;
            size_t cnt = 0, cap = 0;
            if (first) {
                cap = 4u;
                tmp = (Expr **)malloc(cap * sizeof(Expr *));
                if (tmp) tmp[cnt++] = first;
            }
            while (ps_match(p, TOK_COMMA)) {
                if (ps_check(p, TOK_RBRACKET)) break;
                Expr *el = ps_parse_expr_bp(p, 0);
                if (!el) break;
                if (cnt == cap) {
                    size_t nc = cap ? cap * 2u : 4u;
                    Expr **g = (Expr **)realloc(tmp, nc * sizeof(Expr *));
                    if (!g) break;
                    tmp = g; cap = nc;
                }
                tmp[cnt++] = el;
            }
            ps_expect(p, TOK_RBRACKET, 11, "diharapkan ']' penutup array literal");
            p->allow_struct_lit = prev_allow;
            Expr *e = ps_alloc_expr(p, EXPR_ARRAY_LIT, sp);
            e->as.array_lit.elem_count = cnt;
            if (cnt > 0 && tmp) {
                e->as.array_lit.elems = (Expr **)arena_alloc(p->arena, cnt * sizeof(Expr *), 8u);
                if (e->as.array_lit.elems) memcpy(e->as.array_lit.elems, tmp, cnt * sizeof(Expr *));
            }
            free(tmp);
            return e;
        }
        case TOK_LPAREN: {
            ps_advance(p);
            bool prev_allow = p->allow_struct_lit;
            p->allow_struct_lit = true;
            Expr *inner = ps_parse_expr_bp(p, 0);
            p->allow_struct_lit = prev_allow;
            ps_expect(p, TOK_RPAREN, 11, "diharapkan ')' penutup ekspresi");
            return inner;
        }
        case TOK_MINUS:
        case TOK_BANG:
        case TOK_TILDE:
        case TOK_AMP:
        case TOK_STAR: {
            ps_advance(p);
            Expr *operand = ps_parse_expr_bp(p, 130);
            Expr *e = ps_alloc_expr(p, EXPR_UNARY, t->span);
            e->as.unary.op = t->kind;
            e->as.unary.operand = operand;
            return e;
        }
        case TOK_ERROR:
            ps_advance(p);
            p->panic = true;
            return NULL;
        default:
            ps_err_at(p, 12, t->span, "ekspresi tidak valid");
            return NULL;
    }
}

static Expr *parse_call(Parser *p, Expr *callee) {
    SourceSpan sp = ps_cur(p)->span;
    ps_advance(p); /* '(' */

    CallArg *tmp = NULL;
    size_t count = 0;
    size_t cap = 0;

    bool prev_allow = p->allow_struct_lit;
    p->allow_struct_lit = true;

    if (!ps_check(p, TOK_RPAREN)) {
        for (;;) {
            if (ps_at_eof(p)) {
                ps_err_at(p, 11, ps_cur(p)->span, "diharapkan ')' penutup daftar argumen");
                break;
            }
            CallArg arg;
            arg.name = str_view("", 0);
            arg.span = ps_cur(p)->span;
            if (ps_check(p, TOK_IDENT) && ps_peek(p, 1)->kind == TOK_COLON) {
                arg.name = ps_advance(p)->lexeme;
                ps_advance(p); /* ':' */
            }
            arg.value = ps_parse_expr_bp(p, 0);

            if (count == cap) {
                size_t new_cap = cap ? cap * 2u : 4u;
                CallArg *grown = (CallArg *)realloc(tmp, new_cap * sizeof(CallArg));
                if (!grown) { free(tmp); p->allow_struct_lit = prev_allow; return NULL; }
                tmp = grown;
                cap = new_cap;
            }
            tmp[count++] = arg;

            if (ps_match(p, TOK_COMMA)) {
                if (ps_check(p, TOK_RPAREN)) break;
                continue;
            }
            break;
        }
    }
    p->allow_struct_lit = prev_allow;
    ps_expect(p, TOK_RPAREN, 11, "diharapkan ')' penutup daftar argumen");

    Expr *call = ps_alloc_expr(p, EXPR_CALL, sp);
    call->as.call.callee = callee;
    call->as.call.arg_count = count;
    if (callee && callee->kind == EXPR_IDENT && callee->as.ident.type_arg_count > 0) {
        call->as.call.type_args = callee->as.ident.type_args;
        call->as.call.type_arg_count = callee->as.ident.type_arg_count;
    } else if (callee && callee->kind == EXPR_FIELD && callee->as.field.type_arg_count > 0) {
        call->as.call.type_args = callee->as.field.type_args;
        call->as.call.type_arg_count = callee->as.field.type_arg_count;
    }
    if (count > 0) {
        call->as.call.args = (CallArg *)arena_alloc(p->arena, count * sizeof(CallArg), 8u);
        if (call->as.call.args) {
            memcpy(call->as.call.args, tmp, count * sizeof(CallArg));
        }
    }
    free(tmp);
    return call;
}

static Expr *parse_expr_bp_impl(Parser *p, int min_bp) {
    Expr *lhs = parse_primary(p);
    if (!lhs) return NULL;

    for (;;) {
        TokenKind op = ps_cur(p)->kind;
        if (op == TOK_IDENT && str_eq_cstr(ps_cur(p)->lexeme, "or") &&
            ps_peek(p, 1)->kind == TOK_LBRACE && min_bp <= 10) {
            SourceSpan sp = ps_cur(p)->span;
            ps_advance(p);
            Stmt *blk = ps_parse_block(p);
            Expr *oe = ps_alloc_expr(p, EXPR_OR_ELSE, sp);
            oe->as.or_else.expr = lhs;
            oe->as.or_else.fallback = blk;
            lhs = oe;
            continue;
        }
        int lbp = ps_infix_lbp(op);
        if (lbp == 0 || lbp < min_bp) break;

        if (op == TOK_LPAREN) {
            lhs = parse_call(p, lhs);
            if (!lhs) return NULL;
            continue;
        }

        if (op == TOK_QUESTION) {
            SourceSpan sp = ps_cur(p)->span;
            ps_advance(p);
            Expr *te = ps_alloc_expr(p, EXPR_TRY, sp);
            te->as.unary.op = TOK_QUESTION;
            te->as.unary.operand = lhs;
            lhs = te;
            continue;
        }

        if (op == TOK_LBRACKET) {
            SourceSpan sp = ps_cur(p)->span;
            ps_advance(p);
            bool prev_allow = p->allow_struct_lit;
            p->allow_struct_lit = true;
            Expr *idx = ps_parse_expr_bp(p, 0);
            p->allow_struct_lit = prev_allow;
            ps_expect(p, TOK_RBRACKET, 11, "diharapkan ']' penutup indeks");
            Expr *ie = ps_alloc_expr(p, EXPR_INDEX, sp);
            ie->as.index.object = lhs;
            ie->as.index.index = idx;
            lhs = ie;
            continue;
        }

        if (op == TOK_DOT) {
            ps_advance(p);
            const Token *field = ps_expect(p, TOK_IDENT, 10, "diharapkan nama field setelah '.'");
            TypeRef **targs = NULL;
            size_t targ_count = 0;
            try_parse_type_args(p, false, &targs, &targ_count);
            Expr *fe = ps_alloc_expr(p, EXPR_FIELD, field->span);
            fe->as.field.object = lhs;
            fe->as.field.field = field->lexeme;
            fe->as.field.type_args = targs;
            fe->as.field.type_arg_count = targ_count;
            lhs = fe;
            continue;
        }

        if (op == TOK_KW_AS) {
            SourceSpan sp = ps_cur(p)->span;
            ps_advance(p);
            TypeRef *target = ps_parse_type(p);
            Expr *ce = ps_alloc_expr(p, EXPR_CAST, sp);
            ce->as.cast.expr = lhs;
            ce->as.cast.target = target;
            lhs = ce;
            continue;
        }

        SourceSpan sp = ps_cur(p)->span;
        ps_advance(p);
        Expr *rhs = ps_parse_expr_bp(p, lbp + 1);

        Expr *bin = ps_alloc_expr(p, EXPR_BINARY, sp);
        bin->as.binary.op = op;
        bin->as.binary.lhs = lhs;
        bin->as.binary.rhs = rhs;
        lhs = bin;

        if (ps_is_cmp_op(op) && ps_is_cmp_op(ps_cur(p)->kind)) {
            ps_err_at(p, 12, ps_cur(p)->span, "operator perbandingan tidak boleh dirangkai tanpa tanda kurung");
            break;
        }
    }

    return lhs;
}

Expr *ps_parse_expr_bp(Parser *p, int min_bp) {
    if (p->recursion_depth >= CZ_MAX_PARSE_DEPTH) {
        ps_err_at(p, 15, ps_cur(p)->span, "kedalaman nesting ekspresi melebihi batas (256)");
        return NULL;
    }
    p->recursion_depth++;
    Expr *r = parse_expr_bp_impl(p, min_bp);
    p->recursion_depth--;
    return r;
}
