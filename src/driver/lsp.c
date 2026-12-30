#include "lsp.h"

#include "../common/arena.h"
#include "../common/diag.h"
#include "../common/str.h"
#include "../frontend/czi_parser.h"
#include "../frontend/lexer.h"
#include "../frontend/parser.h"
#include "../frontend/sema.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

typedef struct LspDoc {
    char *uri;
    char *text;
    size_t len;
} LspDoc;

typedef struct LspState {
    LspDoc *docs;
    size_t doc_count;
    size_t doc_cap;
    bool shutdown_seen;
} LspState;

static void lsp_state_destroy(LspState *st) {
    for (size_t i = 0; i < st->doc_count; i++) {
        free(st->docs[i].uri);
        free(st->docs[i].text);
    }
    free(st->docs);
    memset(st, 0, sizeof(*st));
}

static LspDoc *lsp_find_doc(LspState *st, const char *uri) {
    for (size_t i = 0; i < st->doc_count; i++) {
        if (strcmp(st->docs[i].uri, uri) == 0) return &st->docs[i];
    }
    return NULL;
}

static void lsp_put_doc(LspState *st, const char *uri, const char *text, size_t len) {
    LspDoc *d = lsp_find_doc(st, uri);
    if (!d) {
        if (st->doc_count == st->doc_cap) {
            size_t nc = st->doc_cap ? st->doc_cap * 2u : 8u;
            LspDoc *g = (LspDoc *)realloc(st->docs, nc * sizeof(LspDoc));
            if (!g) return;
            st->docs = g;
            st->doc_cap = nc;
        }
        d = &st->docs[st->doc_count++];
        size_t ulen = strlen(uri);
        d->uri = (char *)malloc(ulen + 1u);
        if (d->uri) memcpy(d->uri, uri, ulen + 1u);
        d->text = NULL;
        d->len = 0;
    }
    char *copy = (char *)malloc(len + 1u);
    if (!copy) return;
    if (len > 0) memcpy(copy, text, len);
    copy[len] = '\0';
    free(d->text);
    d->text = copy;
    d->len = len;
}

/* Minimal JSON string helpers (safe against embedded quotes/escapes). */
static void json_push_str(StrBuf *sb, const char *s, size_t len) {
    strbuf_push_char(sb, '"');
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') { strbuf_push_char(sb, '\\'); strbuf_push_char(sb, (char)c); }
        else if (c == '\n')        { strbuf_push_cstr(sb, "\\n"); }
        else if (c == '\r')        { strbuf_push_cstr(sb, "\\r"); }
        else if (c == '\t')        { strbuf_push_cstr(sb, "\\t"); }
        else if (c < 0x20u)        { strbuf_push_fmt(sb, "\\u%04x", (unsigned)c); }
        else                       { strbuf_push_char(sb, (char)c); }
    }
    strbuf_push_char(sb, '"');
}

static const char *json_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static const char *json_skip_str(const char *p) {
    if (*p != '"') return p;
    p++;
    while (*p) {
        if (*p == '\\' && p[1]) { p += 2; continue; }
        if (*p == '"') return p + 1;
        p++;
    }
    return p;
}

/* Depth-aware JSON key lookup: finds exact key (not substring inside string values) at matching object scope. */
static const char *json_find_key_val(const char *json, const char *key, bool allow_nested) {
    if (!json || !key) return NULL;
    size_t klen = strlen(key);
    int depth = 0;
    bool expect_key = false;
    const char *p = json;
    while (*p) {
        p = json_skip_ws(p);
        if (!*p) break;
        if (*p == '{') {
            depth++;
            expect_key = true;
            p++;
            continue;
        }
        if (*p == '}') {
            if (depth > 0) depth--;
            expect_key = false;
            p++;
            continue;
        }
        if (*p == '[') { depth++; expect_key = false; p++; continue; }
        if (*p == ']') { if (depth > 0) depth--; expect_key = false; p++; continue; }
        if (*p == ',') { expect_key = (depth > 0); p++; continue; }
        if (*p == '"') {
            bool is_target_scope = allow_nested ? (depth >= 1) : (depth == 1);
            if (expect_key && is_target_scope) {
                const char *ks = p + 1;
                const char *ke = json_skip_str(p);
                if (ke > ks + 1 && (size_t)(ke - ks - 1) == klen && memcmp(ks, key, klen) == 0) {
                    const char *after = json_skip_ws(ke);
                    if (*after == ':') return json_skip_ws(after + 1);
                }
                expect_key = false;
                p = ke;
                continue;
            }
            p = json_skip_str(p);
            expect_key = false;
            continue;
        }
        if (*p == ':') { expect_key = false; p++; continue; }
        p++;
    }
    return NULL;
}

static bool json_extract_string_after(const char *json, const char *key, char **out, size_t *out_len) {
    bool allow_nested = (strcmp(key, "uri") == 0 || strcmp(key, "text") == 0 || strcmp(key, "newName") == 0);
    const char *p = json_find_key_val(json, key, allow_nested);
    if (!p || *p != '"') return false;
    p++;

    StrBuf sb;
    strbuf_init(&sb);
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n')      strbuf_push_char(&sb, '\n');
            else if (*p == 'r') strbuf_push_char(&sb, '\r');
            else if (*p == 't') strbuf_push_char(&sb, '\t');
            else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                unsigned int cp = 0;
                bool ok = true;
                for (int hi = 1; hi <= 4; hi++) {
                    char hc = p[hi];
                    unsigned int nib = 0;
                    if (hc >= '0' && hc <= '9') nib = (unsigned int)(hc - '0');
                    else if (hc >= 'a' && hc <= 'f') nib = (unsigned int)(hc - 'a' + 10);
                    else if (hc >= 'A' && hc <= 'F') nib = (unsigned int)(hc - 'A' + 10);
                    else { ok = false; break; }
                    cp = (cp << 4) | nib;
                }
                if (ok) {
                    strbuf_push_char(&sb, cp < 128u ? (char)cp : '?');
                    p += 4;
                } else {
                    strbuf_push_char(&sb, *p);
                }
            }
            else if (*p == '"' || *p == '\\' || *p == '/') strbuf_push_char(&sb, *p);
            else                strbuf_push_char(&sb, *p);
            p++;
        } else {
            strbuf_push_char(&sb, *p++);
        }
    }
    *out = (char *)malloc(sb.len + 1u);
    if (*out) {
        if (sb.len > 0) memcpy(*out, sb.data, sb.len);
        (*out)[sb.len] = '\0';
        if (out_len) *out_len = sb.len;
    }
    strbuf_destroy(&sb);
    return *out != NULL;
}

static bool json_extract_int_after(const char *json, const char *key, int *out) {
    const char *p = json_find_key_val(json, key, false);
    if (!p) return false;
    return cz_parse_int_checked(p, out);
}

static bool json_extract_nested_int(const char *json, const char *key, int *out) {
    const char *p = json_find_key_val(json, key, true);
    if (!p) return false;
    return cz_parse_int_checked(p, out);
}

static bool is_ident_ch(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

/* Extracts identifier at 0-based (line, character) inside doc->text. */
static bool lsp_ident_at(const LspDoc *doc, int line, int col, char *out, size_t cap) {
    if (!doc || !doc->text || line < 0 || col < 0 || cap < 2u) return false;
    int cl = 0;
    size_t i = 0;
    while (i < doc->len && cl < line) {
        if (doc->text[i] == '\n') cl++;
        i++;
    }
    if (cl != line) return false;
    size_t line_start = i;
    size_t line_end = i;
    while (line_end < doc->len && doc->text[line_end] != '\n' && doc->text[line_end] != '\r') line_end++;
    size_t pos = line_start + (size_t)col;
    if (pos > line_end) return false;
    if (pos == line_end && pos > line_start) pos--;
    if (!is_ident_ch((unsigned char)doc->text[pos]) && pos > line_start &&
        is_ident_ch((unsigned char)doc->text[pos - 1u])) {
        pos--;
    }
    if (!is_ident_ch((unsigned char)doc->text[pos])) return false;
    size_t s = pos, e = pos;
    while (s > line_start && is_ident_ch((unsigned char)doc->text[s - 1u])) s--;
    while (e < line_end && is_ident_ch((unsigned char)doc->text[e])) e++;
    size_t n = e - s;
    if (n == 0 || n >= cap) return false;
    memcpy(out, doc->text + s, n);
    out[n] = '\0';
    return true;
}

static bool uri_is_czi(const char *uri) {
    size_t n = strlen(uri);
    return n >= 4u && strcmp(uri + n - 4u, ".czi") == 0;
}

static bool lsp_find_decl_info(
    const LspDoc *doc,
    const char *name,
    int *out_line,
    int *out_col,
    int *out_len,
    StrBuf *out_sig
) {
    DiagList diags; diag_init(&diags);
    Arena arena; arena_init(&arena, 65536u);
    Program prog; CziDoc czi;
    memset(&prog, 0, sizeof(prog)); memset(&czi, 0, sizeof(czi));
    bool is_czi = false;
    bool found = false;
    StrView fv = str_from_cstr(doc->uri);
    StrView sv = str_view(doc->text, doc->len);
    size_t nlen = strlen(name);
    if (uri_is_czi(doc->uri)) {
        (void)parse_czi(fv, sv, &arena, &diags, &czi);
        is_czi = true;
    } else {
        Lexer lex; TokenVec toks;
        lexer_init(&lex, fv, sv, LEX_MODE_CZ, &diags);
        if (lexer_tokenize_all(&lex, &toks)) {
            (void)parse_program(&toks, sv, &arena, &diags, &prog);
        }
        token_vec_destroy(&toks);
    }
    if (!is_czi) {
        for (size_t i = 0; i < prog.decl_count; i++) {
            const Decl *d = prog.decls[i];
            if (d->name.len == nlen && memcmp(d->name.data, name, nlen) == 0) {
                found = true;
                *out_line = d->span.line > 0 ? (int)d->span.line - 1 : 0;
                *out_col = d->span.col > 0 ? (int)d->span.col - 1 : 0;
                *out_len = (int)nlen;
                if (out_sig) {
                    const char *kind_s = "decl";
                    if (d->kind == DECL_FN) kind_s = "fn";
                    else if (d->kind == DECL_EXTERN_FN) kind_s = "extern fn";
                    else if (d->kind == DECL_STRUCT) kind_s = "struct";
                    else if (d->kind == DECL_ENUM) kind_s = "enum";
                    else if (d->kind == DECL_CONST) kind_s = "const";
                    else if (d->kind == DECL_STATE) kind_s = "state";
                    strbuf_push_fmt(out_sig, "```cz\n%s %s\n```", kind_s, name);
                }
                break;
            }
        }
    }
    arena_destroy(&arena);
    diag_destroy(&diags);
    return found;
}

static void lsp_build_hover_json(const LspState *st, const LspDoc *doc, const char *name, int req_id, StrBuf *out) {
    int ln = 0, col = 0, slen = 0;
    StrBuf sig; strbuf_init(&sig);
    bool found = lsp_find_decl_info(doc, name, &ln, &col, &slen, &sig);
    if (!found) {
        for (size_t i = 0; i < st->doc_count && !found; i++) {
            if (&st->docs[i] == doc) continue;
            found = lsp_find_decl_info(&st->docs[i], name, &ln, &col, &slen, &sig);
        }
    }
    if (found) {
        strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":", req_id);
        json_push_str(out, sig.data, sig.len);
        strbuf_push_cstr(out, "}}}");
    } else {
        strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":null}", req_id);
    }
    strbuf_destroy(&sig);
}

static void lsp_build_definition_json(const LspState *st, const LspDoc *doc, const char *name, int req_id, StrBuf *out) {
    int ln = 0, col = 0, slen = 0;
    const LspDoc *hit_doc = doc;
    bool found = lsp_find_decl_info(doc, name, &ln, &col, &slen, NULL);
    if (!found) {
        for (size_t i = 0; i < st->doc_count && !found; i++) {
            if (&st->docs[i] == doc) continue;
            if (lsp_find_decl_info(&st->docs[i], name, &ln, &col, &slen, NULL)) {
                hit_doc = &st->docs[i];
                found = true;
            }
        }
    }
    if (found) {
        strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"uri\":", req_id);
        json_push_str(out, hit_doc->uri, strlen(hit_doc->uri));
        strbuf_push_fmt(out, ",\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}}}",
                        ln, col, ln, col + slen);
    } else {
        strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":null}", req_id);
    }
}

static void lsp_build_rename_json(const LspDoc *doc, const char *old_name, const char *new_name, int req_id, StrBuf *out) {
    size_t olen = strlen(old_name);
    strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"changes\":{", req_id);
    json_push_str(out, doc->uri, strlen(doc->uri));
    strbuf_push_cstr(out, ":[");
    bool first = true;
    int line = 0, col = 0;
    for (size_t i = 0; i < doc->len; ) {
        if (doc->text[i] == '\n') { line++; col = 0; i++; continue; }
        if (doc->text[i] == '/' && i + 1u < doc->len && doc->text[i + 1u] == '/') {
            while (i < doc->len && doc->text[i] != '\n') i++;
            continue;
        }
        if (doc->text[i] == '"') {
            i++; col++;
            while (i < doc->len && doc->text[i] != '"' && doc->text[i] != '\n') {
                if (doc->text[i] == '\\' && i + 1u < doc->len) { i += 2; col += 2; continue; }
                i++; col++;
            }
            if (i < doc->len && doc->text[i] == '"') { i++; col++; }
            continue;
        }
        if (is_ident_ch((unsigned char)doc->text[i])) {
            size_t s = i; int sc = col;
            while (i < doc->len && is_ident_ch((unsigned char)doc->text[i])) { i++; col++; }
            if (i - s == olen && memcmp(doc->text + s, old_name, olen) == 0) {
                if (!first) strbuf_push_char(out, ',');
                first = false;
                strbuf_push_fmt(out, "{\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}},\"newText\":",
                                line, sc, line, sc + (int)olen);
                json_push_str(out, new_name, strlen(new_name));
                strbuf_push_char(out, '}');
            }
            continue;
        }
        i++; col++;
    }
    strbuf_push_cstr(out, "]}}}");
}

static void lsp_build_references_json(const LspState *st, const char *name, int req_id, StrBuf *out) {
    size_t nlen = strlen(name);
    strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":[", req_id);
    bool first = true;
    for (size_t di = 0; di < st->doc_count; di++) {
        const LspDoc *doc = &st->docs[di];
        int line = 0, col = 0;
        for (size_t i = 0; i < doc->len; ) {
            if (doc->text[i] == '\n') { line++; col = 0; i++; continue; }
            if (doc->text[i] == '/' && i + 1u < doc->len && doc->text[i + 1u] == '/') {
                while (i < doc->len && doc->text[i] != '\n') i++;
                continue;
            }
            if (doc->text[i] == '"') {
                i++; col++;
                while (i < doc->len && doc->text[i] != '"' && doc->text[i] != '\n') {
                    if (doc->text[i] == '\\' && i + 1u < doc->len) { i += 2; col += 2; continue; }
                    i++; col++;
                }
                if (i < doc->len && doc->text[i] == '"') { i++; col++; }
                continue;
            }
            if (is_ident_ch((unsigned char)doc->text[i])) {
                size_t s = i; int sc = col;
                while (i < doc->len && is_ident_ch((unsigned char)doc->text[i])) { i++; col++; }
                if (i - s == nlen && memcmp(doc->text + s, name, nlen) == 0) {
                    if (!first) strbuf_push_char(out, ',');
                    first = false;
                    strbuf_push_cstr(out, "{\"uri\":");
                    json_push_str(out, doc->uri, strlen(doc->uri));
                    strbuf_push_fmt(out, ",\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}}",
                                    line, sc, line, sc + (int)nlen);
                }
                continue;
            }
            i++; col++;
        }
    }
    strbuf_push_cstr(out, "]}");
}

static void lsp_build_workspace_symbols_json(const LspState *st, const char *query, int req_id, StrBuf *out) {
    strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":[", req_id);
    bool first = true;
    for (size_t di = 0; di < st->doc_count; di++) {
        const LspDoc *doc = &st->docs[di];
        if (uri_is_czi(doc->uri)) continue;
        DiagList diags; diag_init(&diags);
        Arena arena; arena_init(&arena, 65536u);
        Lexer lex; TokenVec toks;
        StrView fv = str_from_cstr(doc->uri);
        StrView sv = str_view(doc->text, doc->len);
        lexer_init(&lex, fv, sv, LEX_MODE_CZ, &diags);
        if (lexer_tokenize_all(&lex, &toks)) {
            Program prog; memset(&prog, 0, sizeof(prog));
            if (parse_program(&toks, sv, &arena, &diags, &prog)) {
                for (size_t i = 0; i < prog.decl_count; i++) {
                    const Decl *d = prog.decls[i];
                    if (d->name.len == 0) continue;
                    char nm[128];
                    size_t nl = d->name.len < sizeof(nm) - 1u ? d->name.len : sizeof(nm) - 1u;
                    memcpy(nm, d->name.data, nl); nm[nl] = '\0';
                    if (query && query[0] != '\0' && strstr(nm, query) == NULL) continue;
                    int kind = 12;
                    if (d->kind == DECL_STRUCT || d->kind == DECL_ENUM) kind = 23;
                    else if (d->kind == DECL_CONST) kind = 14;
                    int ln = d->span.line > 0 ? (int)d->span.line - 1 : 0;
                    if (!first) strbuf_push_char(out, ',');
                    first = false;
                    strbuf_push_cstr(out, "{\"name\":");
                    json_push_str(out, nm, nl);
                    strbuf_push_fmt(out, ",\"kind\":%d,\"location\":{\"uri\":", kind);
                    json_push_str(out, doc->uri, strlen(doc->uri));
                    strbuf_push_fmt(out, ",\"range\":{\"start\":{\"line\":%d,\"character\":0},\"end\":{\"line\":%d,\"character\":%d}}}}",
                                    ln, ln, (int)nl);
                }
            }
        }
        token_vec_destroy(&toks);
        arena_destroy(&arena);
        diag_destroy(&diags);
    }
    strbuf_push_cstr(out, "]}");
}

static void lsp_build_sig_help_json(const LspState *st, const LspDoc *doc, int line, int ch, int req_id, StrBuf *out) {
    /* Locate byte offset for (line, ch), then scan back to enclosing '(' and callee identifier. */
    int cur_l = 0, cur_c = 0;
    size_t pos = doc->len;
    for (size_t i = 0; i < doc->len; i++) {
        if (cur_l == line && cur_c == ch) { pos = i; break; }
        if (doc->text[i] == '\n') { cur_l++; cur_c = 0; } else cur_c++;
    }
    int depth = 0;
    size_t lparen = doc->len;
    for (size_t i = pos; i > 0; i--) {
        char c = doc->text[i - 1u];
        if (c == ')') depth++;
        else if (c == '(') {
            if (depth == 0) { lparen = i - 1u; break; }
            depth--;
        }
    }
    if (lparen < doc->len) {
        size_t e = lparen;
        while (e > 0 && (doc->text[e - 1u] == ' ' || doc->text[e - 1u] == '\t')) e--;
        size_t s = e;
        while (s > 0 && is_ident_ch((unsigned char)doc->text[s - 1u])) s--;
        if (e > s && e - s < 127u) {
            char name[128];
            memcpy(name, doc->text + s, e - s);
            name[e - s] = '\0';
            int ln = 0, col = 0, slen = 0;
            StrBuf sig; strbuf_init(&sig);
            bool found = lsp_find_decl_info(doc, name, &ln, &col, &slen, &sig);
            if (!found) {
                for (size_t k = 0; k < st->doc_count && !found; k++) {
                    if (&st->docs[k] == doc) continue;
                    found = lsp_find_decl_info(&st->docs[k], name, &ln, &col, &slen, &sig);
                }
            }
            if (found) {
                strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"signatures\":[{\"label\":", req_id);
                json_push_str(out, name, e - s);
                strbuf_push_cstr(out, ",\"documentation\":{\"kind\":\"markdown\",\"value\":");
                json_push_str(out, sig.data, sig.len);
                strbuf_push_cstr(out, "}}],\"activeSignature\":0,\"activeParameter\":0}}");
                strbuf_destroy(&sig);
                return;
            }
            strbuf_destroy(&sig);
        }
    }
    strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":null}", req_id);
}

static void lsp_build_code_actions_json(const LspDoc *doc, int req_id, StrBuf *out) {
    static const struct { const char *sym; const char *mod; } HINTS[] = {
        { "println", "std.sys" }, { "sha256_hash", "std.crypto" }, { "json_get_i64", "std.json" },
        { "thread_spawn", "std.thread" }, { "chan_i64_init", "std.sync" }, { "regex_match", "std.regex" },
        { "csv_next_field", "std.csv" }, { "toml_get_str", "std.toml" }, { "web_router_init", "std.web" },
        { "orm_select_by_id", "std.orm" }, { "mlkem768_keygen", "std.pqc" }, { "ed25519_sign", "std.ed25519" },
        { "qr_encode_m", "std.matrix2d" }, { "zlib_store_encode", "std.compress" }, { "image_encode_bmp_rgb", "std.image" }
    };
    strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":[", req_id);
    bool first = true;
    for (size_t i = 0; i < sizeof(HINTS) / sizeof(HINTS[0]); i++) {
        char use_line[64];
        snprintf(use_line, sizeof(use_line), "use %s", HINTS[i].mod);
        if (strstr(doc->text, HINTS[i].sym) != NULL && strstr(doc->text, use_line) == NULL) {
            if (!first) strbuf_push_char(out, ',');
            first = false;
            strbuf_push_fmt(out, "{\"title\":\"Import %s\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{", HINTS[i].mod);
            json_push_str(out, doc->uri, strlen(doc->uri));
            strbuf_push_fmt(out, ":[{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":0}},\"newText\":\"%s\\n\"}]}}}", use_line);
        }
    }
    strbuf_push_cstr(out, "]}");
}

static void lsp_send(const char *body, size_t len) {
    fprintf(stdout, "Content-Length: %zu\r\n\r\n", len);
    if (len > 0) fwrite(body, 1, len, stdout);
    fflush(stdout);
}

static void lsp_analyze_doc(const LspDoc *doc, DiagList *diags, Program *prog_out, CziDoc *czi_out, Arena *arena, bool *is_czi_out) {
    bool is_czi = uri_is_czi(doc->uri);
    if (is_czi_out) *is_czi_out = is_czi;
    StrView fv = str_from_cstr(doc->uri);
    StrView sv = str_view(doc->text, doc->len);
    if (is_czi) {
        if (czi_out) {
            memset(czi_out, 0, sizeof(*czi_out));
            (void)parse_czi(fv, sv, arena, diags, czi_out);
        }
        return;
    }
    Lexer lex;
    TokenVec toks;
    lexer_init(&lex, fv, sv, LEX_MODE_CZ, diags);
    if (!lexer_tokenize_all(&lex, &toks)) { token_vec_destroy(&toks); return; }
    Program prog;
    memset(&prog, 0, sizeof(prog));
    if (parse_program(&toks, sv, arena, diags, &prog)) {
        if (prog_out) *prog_out = prog;
        SemaResult sema;
        memset(&sema, 0, sizeof(sema));
        (void)sema_analyze(&prog, sv, diags, &sema);
        sema_result_destroy(&sema);
    }
    token_vec_destroy(&toks);
}

static void lsp_build_diagnostics_json(const LspDoc *doc, StrBuf *out) {
    DiagList diags;
    diag_init(&diags);
    Arena arena;
    arena_init(&arena, 65536u);
    Program prog;
    CziDoc czi;
    memset(&prog, 0, sizeof(prog));
    memset(&czi, 0, sizeof(czi));
    bool is_czi = false;
    lsp_analyze_doc(doc, &diags, &prog, &czi, &arena, &is_czi);

    strbuf_push_cstr(out, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":");
    json_push_str(out, doc->uri, strlen(doc->uri));
    strbuf_push_cstr(out, ",\"diagnostics\":[");
    for (size_t i = 0; i < diags.count; i++) {
        const DiagEntry *d = &diags.items[i];
        int ln = d->span.line > 0 ? (int)d->span.line - 1 : 0;
        int col = d->span.col > 0 ? (int)d->span.col - 1 : 0;
        int end_col = col + (d->span.len > 0 ? (int)d->span.len : 1);
        int sev = (d->severity == DIAG_WARN) ? 2 : 1;
        if (i > 0) strbuf_push_char(out, ',');
        strbuf_push_fmt(out, "{\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}},\"severity\":%d,\"code\":\"CZ%03u\",\"source\":\"cz\",\"message\":",
                        ln, col, ln, end_col, sev, d->code);
        json_push_str(out, d->message.data ? d->message.data : "", d->message.len);
        strbuf_push_char(out, '}');
    }
    strbuf_push_cstr(out, "]}}");

    arena_destroy(&arena);
    diag_destroy(&diags);
}

static void lsp_build_symbols_json(const LspDoc *doc, int req_id, StrBuf *out) {
    DiagList diags;
    diag_init(&diags);
    Arena arena;
    arena_init(&arena, 65536u);
    Program prog;
    CziDoc czi;
    memset(&prog, 0, sizeof(prog));
    memset(&czi, 0, sizeof(czi));
    bool is_czi = false;
    lsp_analyze_doc(doc, &diags, &prog, &czi, &arena, &is_czi);

    strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":[", req_id);
    bool first = true;
    if (is_czi) {
        for (size_t i = 0; i < czi.decl_count; i++) {
            const CziDecl *cd = czi.decls[i];
            int ln = cd->span.line > 0 ? (int)cd->span.line - 1 : 0;
            if (!first) strbuf_push_char(out, ',');
            first = false;
            strbuf_push_cstr(out, "{\"name\":");
            json_push_str(out, cd->name.data, cd->name.len);
            strbuf_push_fmt(out, ",\"kind\":5,\"location\":{\"uri\":");
            json_push_str(out, doc->uri, strlen(doc->uri));
            strbuf_push_fmt(out, ",\"range\":{\"start\":{\"line\":%d,\"character\":0},\"end\":{\"line\":%d,\"character\":1}}}}", ln, ln);
        }
    } else {
        for (size_t i = 0; i < prog.decl_count; i++) {
            const Decl *d = prog.decls[i];
            if (d->name.len == 0) continue;
            int kind = 12; /* Function */
            if (d->kind == DECL_STRUCT || d->kind == DECL_ENUM) kind = 23;
            else if (d->kind == DECL_CONST) kind = 14;
            int ln = d->span.line > 0 ? (int)d->span.line - 1 : 0;
            if (!first) strbuf_push_char(out, ',');
            first = false;
            strbuf_push_cstr(out, "{\"name\":");
            json_push_str(out, d->name.data, d->name.len);
            strbuf_push_fmt(out, ",\"kind\":%d,\"location\":{\"uri\":", kind);
            json_push_str(out, doc->uri, strlen(doc->uri));
            strbuf_push_fmt(out, ",\"range\":{\"start\":{\"line\":%d,\"character\":0},\"end\":{\"line\":%d,\"character\":1}}}}", ln, ln);
        }
    }
    strbuf_push_cstr(out, "]}");
    arena_destroy(&arena);
    diag_destroy(&diags);
}

static void lsp_build_completion_json(int req_id, StrBuf *out) {
    static const char *ITEMS[] = {
        "fn", "async", "await", "let", "var", "const", "struct", "packed", "enum",
        "trait", "impl", "match", "if", "else", "while", "for", "in", "return",
        "defer", "extern", "use", "sizeof", "as", "window", "column", "row",
        "label", "button", "input", "checkbox", "progress", "slider",
        "textarea", "tab", "list", "state", "on"
    };
    strbuf_push_fmt(out, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":[", req_id);
    for (size_t i = 0; i < sizeof(ITEMS) / sizeof(ITEMS[0]); i++) {
        if (i > 0) strbuf_push_char(out, ',');
        strbuf_push_fmt(out, "{\"label\":\"%s\",\"kind\":14}", ITEMS[i]);
    }
    strbuf_push_cstr(out, "]}");
}

static void lsp_handle_message(LspState *st, const char *json, bool send_io, StrBuf *capture) {
    char *method = NULL;
    int req_id = -1;
    bool has_id = json_extract_int_after(json, "id", &req_id);
    (void)json_extract_string_after(json, "method", &method, NULL);
    if (!method) return;

    StrBuf resp;
    strbuf_init(&resp);

    if (strcmp(method, "initialize") == 0) {
        strbuf_push_fmt(&resp,
            "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":{\"capabilities\":{"
            "\"textDocumentSync\":1,"
            "\"hoverProvider\":true,"
            "\"completionProvider\":{\"triggerCharacters\":[\".\",\":\"]},"
            "\"definitionProvider\":true,"
            "\"referencesProvider\":true,"
            "\"workspaceSymbolProvider\":true,"
            "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
            "\"codeActionProvider\":true,"
            "\"renameProvider\":true,"
            "\"documentSymbolProvider\":true},"
            "\"serverInfo\":{\"name\":\"cz-lsp\",\"version\":\"8.5.0\"}}}",
            has_id ? req_id : 1);
    } else if (strcmp(method, "shutdown") == 0) {
        st->shutdown_seen = true;
        strbuf_push_fmt(&resp, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":null}", has_id ? req_id : 0);
    } else if (strcmp(method, "textDocument/didOpen") == 0 || strcmp(method, "textDocument/didChange") == 0 ||
               strcmp(method, "textDocument/didSave") == 0) {
        char *uri = NULL, *text = NULL;
        size_t tlen = 0;
        if (json_extract_string_after(json, "uri", &uri, NULL)) {
            if (json_extract_string_after(json, "text", &text, &tlen)) {
                lsp_put_doc(st, uri, text, tlen);
            }
            LspDoc *d = lsp_find_doc(st, uri);
            if (d) lsp_build_diagnostics_json(d, &resp);
        }
        free(uri); free(text);
    } else if (strcmp(method, "textDocument/documentSymbol") == 0) {
        char *uri = NULL;
        if (json_extract_string_after(json, "uri", &uri, NULL)) {
            LspDoc *d = lsp_find_doc(st, uri);
            if (d) lsp_build_symbols_json(d, has_id ? req_id : 0, &resp);
        }
        free(uri);
    } else if (strcmp(method, "textDocument/completion") == 0) {
        lsp_build_completion_json(has_id ? req_id : 0, &resp);
    } else if (strcmp(method, "textDocument/hover") == 0) {
        char *uri = NULL;
        int line = 0, ch = 0;
        if (json_extract_string_after(json, "uri", &uri, NULL) &&
            json_extract_nested_int(json, "line", &line) &&
            json_extract_nested_int(json, "character", &ch)) {
            LspDoc *d = lsp_find_doc(st, uri);
            char sym[128];
            if (d && lsp_ident_at(d, line, ch, sym, sizeof(sym))) {
                lsp_build_hover_json(st, d, sym, has_id ? req_id : 0, &resp);
            } else {
                strbuf_push_fmt(&resp, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":null}", has_id ? req_id : 0);
            }
        }
        free(uri);
    } else if (strcmp(method, "textDocument/definition") == 0) {
        char *uri = NULL;
        int line = 0, ch = 0;
        if (json_extract_string_after(json, "uri", &uri, NULL) &&
            json_extract_nested_int(json, "line", &line) &&
            json_extract_nested_int(json, "character", &ch)) {
            LspDoc *d = lsp_find_doc(st, uri);
            char sym[128];
            if (d && lsp_ident_at(d, line, ch, sym, sizeof(sym))) {
                lsp_build_definition_json(st, d, sym, has_id ? req_id : 0, &resp);
            } else {
                strbuf_push_fmt(&resp, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":null}", has_id ? req_id : 0);
            }
        }
        free(uri);
    } else if (strcmp(method, "textDocument/rename") == 0) {
        char *uri = NULL, *new_name = NULL;
        int line = 0, ch = 0;
        if (json_extract_string_after(json, "uri", &uri, NULL) &&
            json_extract_string_after(json, "newName", &new_name, NULL) &&
            json_extract_nested_int(json, "line", &line) &&
            json_extract_nested_int(json, "character", &ch)) {
            LspDoc *d = lsp_find_doc(st, uri);
            char sym[128];
            if (d && lsp_ident_at(d, line, ch, sym, sizeof(sym))) {
                lsp_build_rename_json(d, sym, new_name, has_id ? req_id : 0, &resp);
            } else {
                strbuf_push_fmt(&resp, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":null}", has_id ? req_id : 0);
            }
        }
        free(uri); free(new_name);
    } else if (strcmp(method, "textDocument/references") == 0) {
        char *uri = NULL;
        int line = 0, ch = 0;
        if (json_extract_string_after(json, "uri", &uri, NULL) &&
            json_extract_nested_int(json, "line", &line) &&
            json_extract_nested_int(json, "character", &ch)) {
            LspDoc *d = lsp_find_doc(st, uri);
            char sym[128];
            if (d && lsp_ident_at(d, line, ch, sym, sizeof(sym))) {
                lsp_build_references_json(st, sym, has_id ? req_id : 0, &resp);
            } else {
                strbuf_push_fmt(&resp, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":[]}", has_id ? req_id : 0);
            }
        }
        free(uri);
    } else if (strcmp(method, "workspace/symbol") == 0) {
        char *query = NULL;
        (void)json_extract_string_after(json, "query", &query, NULL);
        lsp_build_workspace_symbols_json(st, query ? query : "", has_id ? req_id : 0, &resp);
        free(query);
    } else if (strcmp(method, "textDocument/signatureHelp") == 0) {
        char *uri = NULL;
        int line = 0, ch = 0;
        if (json_extract_string_after(json, "uri", &uri, NULL) &&
            json_extract_nested_int(json, "line", &line) &&
            json_extract_nested_int(json, "character", &ch)) {
            LspDoc *d = lsp_find_doc(st, uri);
            if (d) lsp_build_sig_help_json(st, d, line, ch, has_id ? req_id : 0, &resp);
            else strbuf_push_fmt(&resp, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":null}", has_id ? req_id : 0);
        }
        free(uri);
    } else if (strcmp(method, "textDocument/codeAction") == 0) {
        char *uri = NULL;
        if (json_extract_string_after(json, "uri", &uri, NULL)) {
            LspDoc *d = lsp_find_doc(st, uri);
            if (d) lsp_build_code_actions_json(d, has_id ? req_id : 0, &resp);
            else strbuf_push_fmt(&resp, "{\"jsonrpc\":\"2.0\",\"id\":%d,\"result\":[]}", has_id ? req_id : 0);
        }
        free(uri);
    }

    if (resp.len > 0) {
        if (send_io) lsp_send(resp.data, resp.len);
        if (capture) { strbuf_push_bytes(capture, resp.data, resp.len); strbuf_push_char(capture, '\n'); }
    }
    strbuf_destroy(&resp);
    free(method);
}

int driver_lsp(bool self_test) {
    if (self_test) {
        LspState st;
        memset(&st, 0, sizeof(st));
        StrBuf cap;
        strbuf_init(&cap);
        lsp_handle_message(&st, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}", false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{"
            "\"uri\":\"file:///test.cz\",\"text\":\"fn hello() -> i32 { println(\\\"hi\\\"); return 7 }\\nfn main() -> i32 { return hello() }\\n\"}}}", false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"file:///test.cz\"}}}",
            false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"textDocument/completion\",\"params\":{}}", false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"file:///test.cz\"},\"position\":{\"line\":0,\"character\":4}}}",
            false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"textDocument/definition\",\"params\":{\"textDocument\":{\"uri\":\"file:///test.cz\"},\"position\":{\"line\":0,\"character\":4}}}",
            false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"textDocument/rename\",\"params\":{\"textDocument\":{\"uri\":\"file:///test.cz\"},\"position\":{\"line\":0,\"character\":4},\"newName\":\"greet\"}}",
            false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"textDocument/references\",\"params\":{\"textDocument\":{\"uri\":\"file:///test.cz\"},\"position\":{\"line\":0,\"character\":4}}}",
            false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"workspace/symbol\",\"params\":{\"query\":\"hel\"}}",
            false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"textDocument/signatureHelp\",\"params\":{\"textDocument\":{\"uri\":\"file:///test.cz\"},\"position\":{\"line\":1,\"character\":32}}}",
            false, &cap);
        lsp_handle_message(&st,
            "{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"textDocument/codeAction\",\"params\":{\"textDocument\":{\"uri\":\"file:///test.cz\"}}}",
            false, &cap);
        lsp_handle_message(&st, "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"shutdown\"}", false, &cap);

        bool ok = cap.data &&
                  strstr(cap.data, "\"cz-lsp\"") != NULL &&
                  strstr(cap.data, "publishDiagnostics") != NULL &&
                  strstr(cap.data, "\"hello\"") != NULL &&
                  strstr(cap.data, "\"checkbox\"") != NULL &&
                  strstr(cap.data, "fn hello") != NULL &&
                  strstr(cap.data, "\"greet\"") != NULL &&
                  strstr(cap.data, "\"referencesProvider\":true") != NULL &&
                  strstr(cap.data, "\"signatures\"") != NULL &&
                  strstr(cap.data, "Import std.sys") != NULL &&
                  st.shutdown_seen;
        lsp_state_destroy(&st);
        strbuf_destroy(&cap);
        if (!ok) { fprintf(stderr, "LSP_SELF_TEST_FAIL\n"); return 1; }
        puts("LSP_OK:caps=10,diags=ok,syms=ok,completion=ok,hover=ok,definition=ok,rename=ok,refs=ok,wsym=ok,sig=ok,codeaction=ok");
        return 0;
    }

#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    LspState st;
    memset(&st, 0, sizeof(st));

    for (;;) {
        char line[256];
        size_t content_len = 0;
        bool got_header = false;
        while (fgets(line, sizeof(line), stdin)) {
            got_header = true;
            if (strcmp(line, "\r\n") == 0 || strcmp(line, "\n") == 0) break;
            if (strncmp(line, "Content-Length:", 15) == 0) {
                content_len = (size_t)strtoul(line + 15, NULL, 10);
            }
        }
        if (!got_header) break;
        if (content_len == 0 || content_len > (16u * 1024u * 1024u)) continue;
        char *body = (char *)malloc(content_len + 1u);
        if (!body) break;
        size_t n = fread(body, 1, content_len, stdin);
        body[n] = '\0';
        lsp_handle_message(&st, body, true, NULL);
        free(body);
        if (st.shutdown_seen) break;
    }
    lsp_state_destroy(&st);
    return 0;
}
