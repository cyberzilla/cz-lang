#include "czi_parser.h"
#include "lexer.h"

#include <stdlib.h>
#include <string.h>

typedef struct CziParser {
    const TokenVec *tokens;
    size_t pos;
    StrView source_text;
    Arena *arena;
    DiagList *diags;
    bool panic;
} CziParser;

static const Token *cur(const CziParser *p) {
    if (p->pos >= p->tokens->count) return &p->tokens->items[p->tokens->count - 1u];
    return &p->tokens->items[p->pos];
}

static const Token *advance(CziParser *p) {
    const Token *t = cur(p);
    if (t->kind != TOK_EOF) p->pos++;
    return t;
}

static bool check(const CziParser *p, TokenKind k) { return cur(p)->kind == k; }
static bool match(CziParser *p, TokenKind k) { if (check(p, k)) { advance(p); return true; } return false; }

static void skip_terms(CziParser *p) {
    while (check(p, TOK_TERM) || check(p, TOK_SEMI)) advance(p);
}

static void err_at(CziParser *p, uint16_t code, SourceSpan sp, const char *msg) {
    if (!p->panic && p->diags) {
        diag_error(p->diags, code, sp, p->source_text, "%s", msg);
    }
    p->panic = true;
}

static const Token *expect(CziParser *p, TokenKind k, uint16_t code, const char *msg) {
    if (check(p, k)) return advance(p);
    err_at(p, code, cur(p)->span, msg);
    return cur(p);
}

static bool is_imperative_kw(TokenKind k) {
    switch (k) {
        case TOK_KW_FN:
        case TOK_KW_EXTERN:
        case TOK_KW_RETURN:
        case TOK_KW_LET:
        case TOK_KW_VAR:
        case TOK_KW_CONST:
        case TOK_KW_STRUCT:
        case TOK_KW_PACKED:
        case TOK_KW_ENUM:
        case TOK_KW_IF:
        case TOK_KW_ELSE:
        case TOK_KW_MATCH:
        case TOK_KW_WHILE:
        case TOK_KW_FOR:
        case TOK_KW_IN:
        case TOK_KW_BREAK:
        case TOK_KW_CONTINUE:
        case TOK_KW_DEFER:
        case TOK_KW_ASM:
        case TOK_KW_USE:
        case TOK_KW_STATE:
        case TOK_KW_ON:
            return true;
        default:
            return false;
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
}

static uint32_t parse_color_hex(StrView lex) {
    /* Supports #RGB, #RRGGBB (-> 0xFFRRGGBB), and #AARRGGBB (-> 0xAARRGGBB). */
    size_t digits = (lex.len > 1u) ? (lex.len - 1u) : 0u;
    if (digits == 3u) {
        uint32_t r = (uint32_t)hex_val(lex.data[1]);
        uint32_t g = (uint32_t)hex_val(lex.data[2]);
        uint32_t b = (uint32_t)hex_val(lex.data[3]);
        return 0xFF000000u | (r << 20) | (r << 16) | (g << 12) | (g << 8) | (b << 4) | b;
    }
    if (digits == 8u) {
        uint32_t argb = 0;
        for (size_t i = 1u; i <= 8u; i++) {
            argb = (argb << 4u) | (uint32_t)hex_val(lex.data[i]);
        }
        return argb;
    }
    uint32_t rgb = 0;
    for (size_t i = 1u; i < lex.len && i <= 6u; i++) {
        rgb = (rgb << 4u) | (uint32_t)hex_val(lex.data[i]);
    }
    return 0xFF000000u | rgb;
}

static StrView decode_czi_str(Arena *arena, StrView lex) {
    if (lex.len < 2u) return str_view("", 0);
    StrBuf sb;
    strbuf_init(&sb);
    const char *s = lex.data + 1u;
    size_t len = lex.len - 2u;
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\\' && i + 1u < len) {
            i++;
            switch (s[i]) {
                case 'n':  strbuf_push_char(&sb, '\n'); break;
                case 'r':  strbuf_push_char(&sb, '\r'); break;
                case 't':  strbuf_push_char(&sb, '\t'); break;
                case '\\': strbuf_push_char(&sb, '\\'); break;
                case '"':  strbuf_push_char(&sb, '"'); break;
                case '{':  strbuf_push_char(&sb, '{'); break;
                case '}':  strbuf_push_char(&sb, '}'); break;
                default:   strbuf_push_char(&sb, s[i]); break;
            }
        } else {
            strbuf_push_char(&sb, s[i]);
        }
    }
    char *copy = arena_cstrdup(arena, sb.data ? sb.data : "", sb.len);
    size_t olen = sb.len;
    strbuf_destroy(&sb);
    return str_view(copy ? copy : "", olen);
}

static int64_t parse_int_simple(StrView lex) {
    int64_t v = 0;
    for (size_t i = 0; i < lex.len; i++) {
        if (lex.data[i] == '_') continue;
        if (lex.data[i] >= '0' && lex.data[i] <= '9') v = v * 10 + (int64_t)(lex.data[i] - '0');
    }
    return v;
}

static bool parse_props(CziParser *p, CziProp **out_props, size_t *out_count) {
    *out_props = NULL;
    *out_count = 0;
    if (!match(p, TOK_LPAREN)) return true;

    CziProp *tmp = NULL;
    size_t count = 0, cap = 0;
    if (!check(p, TOK_RPAREN)) {
        for (;;) {
            if (is_imperative_kw(cur(p)->kind)) {
                err_at(p, 13, cur(p)->span, "konstruksi imperatif dilarang di dalam *.czi");
                free(tmp);
                return false;
            }
            const Token *pname = expect(p, TOK_IDENT, 10, "diharapkan nama properti UI");
            expect(p, TOK_COLON, 11, "diharapkan ':' setelah nama properti UI");

            CziProp pr;
            memset(&pr, 0, sizeof(pr));
            pr.name = pname->lexeme;
            pr.span = pname->span;

            const Token *vt = cur(p);
            if (vt->kind == TOK_KW_MATCH &&
                (str_eq_cstr(pr.name, "w") || str_eq_cstr(pr.name, "h"))) {
                advance(p);
                pr.kind = CZI_VAL_IDENT;
                pr.str_val = vt->lexeme;
            } else if (is_imperative_kw(vt->kind)) {
                err_at(p, 13, vt->span, "ekspresi atau keyword imperatif dilarang di dalam *.czi");
                free(tmp);
                return false;
            } else if (vt->kind == TOK_STRING) {
                advance(p);
                pr.kind = CZI_VAL_STRING;
                pr.str_val = decode_czi_str(p->arena, vt->lexeme);
            } else if (vt->kind == TOK_INT) {
                advance(p);
                pr.kind = CZI_VAL_INT;
                pr.int_val = parse_int_simple(vt->lexeme);
            } else if (vt->kind == TOK_MINUS && p->pos + 1u < p->tokens->count &&
                       p->tokens->items[p->pos + 1u].kind == TOK_INT) {
                advance(p);
                const Token *nt = advance(p);
                pr.kind = CZI_VAL_INT;
                pr.int_val = -parse_int_simple(nt->lexeme);
            } else if (vt->kind == TOK_FLOAT) {
                advance(p);
                pr.kind = CZI_VAL_FLOAT;
                char buf[64];
                size_t j = 0;
                for (size_t i = 0; i < vt->lexeme.len && j < 63u; i++) {
                    if (vt->lexeme.data[i] != '_') buf[j++] = vt->lexeme.data[i];
                }
                buf[j] = '\0';
                pr.float_val = strtod(buf, NULL);
            } else if (vt->kind == TOK_KW_TRUE || vt->kind == TOK_KW_FALSE) {
                advance(p);
                pr.kind = CZI_VAL_BOOL;
                pr.bool_val = (vt->kind == TOK_KW_TRUE);
            } else if (vt->kind == TOK_COLOR) {
                advance(p);
                pr.kind = CZI_VAL_COLOR;
                pr.color_rgba = parse_color_hex(vt->lexeme);
                pr.str_val = vt->lexeme;
            } else if (vt->kind == TOK_IDENT) {
                advance(p);
                pr.kind = CZI_VAL_IDENT;
                pr.str_val = vt->lexeme;
            } else {
                err_at(p, 12, vt->span, "nilai properti UI tidak valid");
                free(tmp);
                return false;
            }

            if (count == cap) {
                size_t nc = cap ? cap * 2u : 4u;
                CziProp *grown = (CziProp *)realloc(tmp, nc * sizeof(CziProp));
                if (!grown) { free(tmp); return false; }
                tmp = grown; cap = nc;
            }
            tmp[count++] = pr;

            if (match(p, TOK_COMMA)) {
                if (check(p, TOK_RPAREN)) break;
                continue;
            }
            break;
        }
    }
    expect(p, TOK_RPAREN, 11, "diharapkan ')' penutup daftar properti UI");
    *out_count = count;
    if (count > 0) {
        *out_props = (CziProp *)arena_alloc(p->arena, count * sizeof(CziProp), 8u);
        if (*out_props) memcpy(*out_props, tmp, count * sizeof(CziProp));
    }
    free(tmp);
    return !p->panic;
}

static bool parse_children(CziParser *p, CziNode ***out_ch, size_t *out_count) {
    *out_ch = NULL;
    *out_count = 0;
    expect(p, TOK_LBRACE, 11, "diharapkan '{' pembuka blok UI");

    CziNode **tmp = NULL;
    size_t count = 0, cap = 0;
    skip_terms(p);
    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        const Token *kt = cur(p);
        if (is_imperative_kw(kt->kind)) {
            err_at(p, 13, kt->span, "logika imperatif dilarang di dalam file layout *.czi");
            free(tmp);
            return false;
        }
        const Token *kind_tok = expect(p, TOK_IDENT, 10, "diharapkan nama kontrol/container UI");
        if (p->panic) { free(tmp); return false; }

        CziNode *node = (CziNode *)arena_alloc_zero(p->arena, sizeof(CziNode), 8u);
        node->kind = kind_tok->lexeme;
        node->span = kind_tok->span;
        node->widget_id = -1;

        if (!parse_props(p, &node->props, &node->prop_count)) {
            free(tmp);
            return false;
        }
        const CziProp *id_prop = czi_find_prop(node->props, node->prop_count, "id");
        if (id_prop && (id_prop->kind == CZI_VAL_IDENT || id_prop->kind == CZI_VAL_STRING)) {
            node->id = id_prop->str_val;
        }
        if (check(p, TOK_LBRACE)) {
            if (!parse_children(p, &node->children, &node->child_count)) {
                free(tmp);
                return false;
            }
        } else if (check(p, TOK_TERM) || check(p, TOK_SEMI)) {
            skip_terms(p);
        } else if (!check(p, TOK_RBRACE)) {
            err_at(p, 10, cur(p)->span, "diharapkan '{' atau akhir baris setelah kontrol UI");
            free(tmp);
            return false;
        }

        if (count == cap) {
            size_t nc = cap ? cap * 2u : 4u;
            CziNode **grown = (CziNode **)realloc(tmp, nc * sizeof(CziNode *));
            if (!grown) { free(tmp); return false; }
            tmp = grown; cap = nc;
        }
        tmp[count++] = node;
        skip_terms(p);
    }
    expect(p, TOK_RBRACE, 11, "diharapkan '}' penutup blok UI");
    *out_count = count;
    if (count > 0) {
        *out_ch = (CziNode **)arena_alloc(p->arena, count * sizeof(CziNode *), 8u);
        if (*out_ch) memcpy(*out_ch, tmp, count * sizeof(CziNode *));
    }
    free(tmp);
    return !p->panic;
}

static void collect_widgets(
    Arena *arena,
    DiagList *diags,
    StrView source_text,
    CziNode *node,
    CziNode ***list,
    size_t *count,
    size_t *cap,
    size_t decl_start_idx
) {
    (void)arena;
    if (node->id.len > 0) {
        for (size_t i = decl_start_idx; i < *count; i++) {
            if (str_eq((*list)[i]->id, node->id)) {
                diag_error(diags, 41, node->span, source_text,
                           "duplikasi id kontrol UI '%.*s' dalam window/component",
                           (int)node->id.len, node->id.data);
                break;
            }
        }
        node->widget_id = (int32_t)(*count);
        if (*count == *cap) {
            size_t nc = *cap ? *cap * 2u : 8u;
            CziNode **grown = (CziNode **)realloc(*list, nc * sizeof(CziNode *));
            if (grown) { *list = grown; *cap = nc; }
        }
        if (*count < *cap) (*list)[(*count)++] = node;
    }
    for (size_t i = 0; i < node->child_count; i++) {
        collect_widgets(arena, diags, source_text, node->children[i], list, count, cap, decl_start_idx);
    }
}

bool parse_czi(
    StrView file_path,
    StrView source_text,
    Arena *arena,
    DiagList *diags,
    CziDoc *out_doc
) {
    memset(out_doc, 0, sizeof(*out_doc));
    out_doc->file_path = file_path;
    out_doc->source_text = source_text;

    Lexer lex;
    TokenVec toks;
    lexer_init(&lex, file_path, source_text, LEX_MODE_CZI, diags);
    size_t init_errs = diags ? diags->error_count : 0;
    if (!lexer_tokenize_all(&lex, &toks) || (diags && diags->error_count > init_errs)) {
        token_vec_destroy(&toks);
        return false;
    }

    CziParser p;
    memset(&p, 0, sizeof(p));
    p.tokens = &toks;
    p.source_text = source_text;
    p.arena = arena;
    p.diags = diags;

    CziDecl **dtmp = NULL;
    size_t dcount = 0, dcap = 0;

    skip_terms(&p);
    while (!check(&p, TOK_EOF)) {
        const Token *kt = cur(&p);
        if (is_imperative_kw(kt->kind)) {
            err_at(&p, 13, kt->span, "logika imperatif dilarang di dalam file layout *.czi");
            break;
        }
        bool is_comp = false;
        if (match(&p, TOK_KW_WINDOW)) is_comp = false;
        else if (match(&p, TOK_KW_COMPONENT)) is_comp = true;
        else {
            err_at(&p, 10, kt->span, "diharapkan deklarasi 'window' atau 'component' di *.czi");
            break;
        }
        const Token *nt = expect(&p, TOK_IDENT, 10, "diharapkan nama window/component");
        if (p.panic) break;

        CziDecl *decl = (CziDecl *)arena_alloc_zero(arena, sizeof(CziDecl), 8u);
        decl->is_component = is_comp;
        decl->name = nt->lexeme;
        decl->span = kt->span;
        if (!parse_props(&p, &decl->props, &decl->prop_count)) break;
        if (!parse_children(&p, &decl->children, &decl->child_count)) break;

        if (dcount == dcap) {
            size_t nc = dcap ? dcap * 2u : 4u;
            CziDecl **grown = (CziDecl **)realloc(dtmp, nc * sizeof(CziDecl *));
            if (!grown) break;
            dtmp = grown; dcap = nc;
        }
        dtmp[dcount++] = decl;
        skip_terms(&p);
    }

    token_vec_destroy(&toks);

    out_doc->decl_count = dcount;
    if (dcount > 0) {
        out_doc->decls = (CziDecl **)arena_alloc(arena, dcount * sizeof(CziDecl *), 8u);
        if (out_doc->decls) memcpy(out_doc->decls, dtmp, dcount * sizeof(CziDecl *));
    }
    free(dtmp);

    CziNode **wtmp = NULL;
    size_t wcount = 0, wcap = 0;
    for (size_t i = 0; i < out_doc->decl_count; i++) {
        size_t start_idx = wcount;
        for (size_t c = 0; c < out_doc->decls[i]->child_count; c++) {
            collect_widgets(arena, diags, source_text, out_doc->decls[i]->children[c],
                            &wtmp, &wcount, &wcap, start_idx);
        }
    }
    out_doc->widget_count = wcount;
    if (wcount > 0) {
        out_doc->widgets_by_id = (CziNode **)arena_alloc(arena, wcount * sizeof(CziNode *), 8u);
        if (out_doc->widgets_by_id) memcpy(out_doc->widgets_by_id, wtmp, wcount * sizeof(CziNode *));
    }
    free(wtmp);

    return !diags || diags->error_count == init_errs;
}

const CziProp *czi_find_prop(const CziProp *props, size_t count, const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (str_eq_cstr(props[i].name, name)) return &props[i];
    }
    return NULL;
}

static const CziNode *find_in_node(const CziNode *n, StrView widget_id) {
    if (n->id.len > 0 && str_eq(n->id, widget_id)) return n;
    for (size_t i = 0; i < n->child_count; i++) {
        const CziNode *hit = find_in_node(n->children[i], widget_id);
        if (hit) return hit;
    }
    return NULL;
}

const CziNode *czi_find_widget(const CziDoc *doc, StrView win_name, StrView widget_id) {
    if (!doc) return NULL;
    for (size_t i = 0; i < doc->decl_count; i++) {
        if (!str_eq(doc->decls[i]->name, win_name)) continue;
        for (size_t c = 0; c < doc->decls[i]->child_count; c++) {
            const CziNode *hit = find_in_node(doc->decls[i]->children[c], widget_id);
            if (hit) return hit;
        }
    }
    return NULL;
}

static void print_props(const CziProp *props, size_t count, StrBuf *out) {
    if (count == 0) return;
    strbuf_push_char(out, '(');
    for (size_t i = 0; i < count; i++) {
        if (i > 0) strbuf_push_cstr(out, ", ");
        strbuf_push_view(out, props[i].name);
        strbuf_push_cstr(out, ": ");
        switch (props[i].kind) {
            case CZI_VAL_STRING: strbuf_push_fmt(out, "\"%.*s\"", (int)props[i].str_val.len, props[i].str_val.data); break;
            case CZI_VAL_INT:    strbuf_push_fmt(out, "%lld", (long long)props[i].int_val); break;
            case CZI_VAL_FLOAT:  strbuf_push_fmt(out, "%g", props[i].float_val); break;
            case CZI_VAL_BOOL:   strbuf_push_cstr(out, props[i].bool_val ? "true" : "false"); break;
            case CZI_VAL_COLOR:  strbuf_push_fmt(out, "#%06x", (unsigned)(props[i].color_rgba & 0xFFFFFFu)); break;
            case CZI_VAL_IDENT:  strbuf_push_view(out, props[i].str_val); break;
        }
    }
    strbuf_push_char(out, ')');
}

static void print_node(const CziNode *n, int indent, StrBuf *out) {
    for (int i = 0; i < indent; i++) strbuf_push_cstr(out, "    ");
    strbuf_push_view(out, n->kind);
    print_props(n->props, n->prop_count, out);
    if (n->child_count == 0) {
        strbuf_push_char(out, '\n');
        return;
    }
    strbuf_push_cstr(out, " {\n");
    for (size_t i = 0; i < n->child_count; i++) print_node(n->children[i], indent + 1, out);
    for (int i = 0; i < indent; i++) strbuf_push_cstr(out, "    ");
    strbuf_push_cstr(out, "}\n");
}

void czi_print(const CziDoc *doc, StrBuf *out) {
    if (!doc || !out) return;
    for (size_t i = 0; i < doc->decl_count; i++) {
        const CziDecl *d = doc->decls[i];
        strbuf_push_cstr(out, d->is_component ? "component " : "window ");
        strbuf_push_view(out, d->name);
        print_props(d->props, d->prop_count, out);
        strbuf_push_cstr(out, " {\n");
        for (size_t c = 0; c < d->child_count; c++) print_node(d->children[c], 1, out);
        strbuf_push_cstr(out, "}\n");
    }
}
