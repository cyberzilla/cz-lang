#include "common/arena.h"
#include "common/diag.h"
#include "common/str.h"
#include "frontend/lexer.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_fail++; \
        return; \
    } \
} while (0)

static char *read_file_all(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[got] = '\0';
    *out_len = got;
    return buf;
}

static void test_arena(void) {
    Arena a;
    arena_init(&a, 64);

    void *p1 = arena_alloc(&a, 13, 16);
    CHECK(p1 != NULL);
    CHECK(((uintptr_t)p1 % 16u) == 0u);

    void *p2 = arena_alloc(&a, 7, 16);
    CHECK(p2 != NULL);
    CHECK(((uintptr_t)p2 % 16u) == 0u);
    CHECK((unsigned char *)p2 >= (unsigned char *)p1 + 16u);

    /* Trigger a second block with an allocation larger than default_block_size. */
    void *big = arena_alloc_zero(&a, 200, 16);
    CHECK(big != NULL);
    CHECK(((uintptr_t)big % 16u) == 0u);
    CHECK(((unsigned char *)big)[0] == 0);
    CHECK(((unsigned char *)big)[199] == 0);

    /* Duplicate C string safely. */
    char *s = arena_cstrdup(&a, "cz-lang", 7);
    CHECK(s != NULL && strcmp(s, "cz-lang") == 0);

    /* Reject invalid alignment > 16 or non-power-of-two. */
    CHECK(arena_alloc(&a, 8, 3) == NULL);
    CHECK(arena_alloc(&a, 8, 32) == NULL);

    /* Reset should reuse allocated blocks without growing total_allocated. */
    size_t before = a.total_allocated;
    arena_reset(&a);
    void *reused = arena_alloc(&a, 200, 16);
    CHECK(reused != NULL);
    CHECK(((uintptr_t)reused % 16u) == 0u);
    CHECK(a.total_allocated == before);

    arena_destroy(&a);
    g_pass++;
}

static void test_str(void) {
    StrView a = str_from_cstr("Monitor Sensor");
    CHECK(a.len == 14u);
    CHECK(str_starts_with(a, str_from_cstr("Monitor")));
    CHECK(str_ends_with(a, str_from_cstr("Sensor")));
    CHECK(str_eq_cstr(str_slice(a, 8, 14), "Sensor"));
    CHECK(str_hash(str_from_cstr("abc")) == str_hash(str_view("abc", 3)));
    CHECK(str_hash(str_from_cstr("abc")) != str_hash(str_from_cstr("abd")));

    StrBuf sb;
    strbuf_init(&sb);
    CHECK(strbuf_push_cstr(&sb, "CZ"));
    CHECK(strbuf_push_fmt(&sb, "%03u:%s", 21u, "ok"));
    CHECK(str_eq_cstr(strbuf_view(&sb), "CZ021:ok"));
    strbuf_clear(&sb);
    CHECK(sb.len == 0);
    strbuf_destroy(&sb);
    g_pass++;
}

static void test_diag_format(void) {
    DiagList dl;
    diag_init(&dl);
    StrView src = str_from_cstr("let x: u32 = \"hi\"\n");
    SourceSpan sp = { str_from_cstr("test.cz"), 1, 14, 13, 4 };
    CHECK(diag_error(&dl, 21, sp, src, "tipe tidak cocok"));
    CHECK(diag_has_errors(&dl));
    CHECK(dl.error_count == 1u && dl.warn_count == 0u);

    SourceSpan wsp = { str_from_cstr("test.cz"), 1, 5, 4, 1 };
    CHECK(diag_warn(&dl, 100, wsp, src, "variabel tidak dipakai"));
    CHECK(dl.warn_count == 1u);

    StrBuf out;
    strbuf_init(&out);
    diag_format_all(&dl, &out);
    StrView v = strbuf_view(&out);
    CHECK(strstr(v.data, "error[CZ021]: tipe tidak cocok") != NULL);
    CHECK(strstr(v.data, "--> test.cz:1:14") != NULL);
    CHECK(strstr(v.data, "^^^^") != NULL);
    CHECK(strstr(v.data, "warn[CZ100]: variabel tidak dipakai") != NULL);

    strbuf_destroy(&out);
    diag_destroy(&dl);
    g_pass++;
}

static void test_lexer_all_keywords(void) {
    const char *src_c =
        "fn extern return let var const struct packed enum "
        "if else match while for in break continue defer "
        "true false null as sizeof asm use ui window component state on";
    DiagList dl;
    diag_init(&dl);
    Lexer lex;
    TokenVec toks;
    lexer_init(&lex, str_from_cstr("kw.cz"), str_from_cstr(src_c), LEX_MODE_CZ, &dl);
    CHECK(lexer_tokenize_all(&lex, &toks));
    CHECK(!diag_has_errors(&dl));

    size_t kw_count = 0;
    bool saw_contextual_state = false;
    for (size_t i = 0; i < toks.count; i++) {
        if (toks.items[i].kind == TOK_EOF) continue;
        if (toks.items[i].kind == TOK_IDENT && str_eq_cstr(toks.items[i].lexeme, "state")) {
            saw_contextual_state = true;
            continue;
        }
        CHECK(token_is_keyword(toks.items[i].kind));
        kw_count++;
    }
    CHECK(kw_count == 29u);
    CHECK(saw_contextual_state);

    token_vec_destroy(&toks);

    lexer_init(&lex, str_from_cstr("kw.czi"), str_from_cstr("state"), LEX_MODE_CZI, &dl);
    CHECK(lexer_tokenize_all(&lex, &toks));
    CHECK(!diag_has_errors(&dl));
    CHECK(toks.count >= 1u && toks.items[0].kind == TOK_KW_STATE);

    token_vec_destroy(&toks);
    diag_destroy(&dl);
    g_pass++;
}

static void test_lexer_rules_and_edges(void) {
    const char *valid_c =
        "/* outer /* nested */ outer */\n"
        "let a = 1_000 + (\n"
        "    2 * 3\n"
        ")\n"
        "let r = 1..=5\n"
        "let f = 3.14e-2\n"
        "let b = 0b1010_0101\n"
        "let s = \"nilai: {a} {{ok}}\"\n"
        "let c = '\\n'\n"
        "let k = 'é'\n"
        "a <<= 1\n";

    DiagList dl;
    diag_init(&dl);
    Lexer lex;
    TokenVec toks;
    lexer_init(&lex, str_from_cstr("edges.cz"), str_from_cstr(valid_c), LEX_MODE_CZ, &dl);
    CHECK(lexer_tokenize_all(&lex, &toks));
    CHECK(!diag_has_errors(&dl));

    bool saw_dot_dot_eq = false;
    bool saw_interp = false;
    bool saw_shl_eq = false;
    bool saw_float = false;
    bool saw_bin = false;
    uint32_t term_count = 0;
    for (size_t i = 0; i < toks.count; i++) {
        Token *t = &toks.items[i];
        if (t->kind == TOK_DOT_DOT_EQ) saw_dot_dot_eq = true;
        if (t->kind == TOK_STRING && t->has_interp) saw_interp = true;
        if (t->kind == TOK_SHL_EQ) saw_shl_eq = true;
        if (t->kind == TOK_FLOAT) saw_float = true;
        if (t->kind == TOK_INT && str_eq_cstr(t->lexeme, "0b1010_0101")) saw_bin = true;
        if (t->kind == TOK_TERM) term_count++;
    }
    CHECK(saw_dot_dot_eq);
    CHECK(saw_interp);
    CHECK(saw_shl_eq);
    CHECK(saw_float);
    CHECK(saw_bin);
    /* Inside parentheses and after '+', no TOK_TERM should be emitted. */
    CHECK(term_count == 7u);

    token_vec_destroy(&toks);
    diag_destroy(&dl);
    g_pass++;
}

static void expect_lex_error(const char *src_c, LexerMode mode, uint16_t expected_code) {
    DiagList dl;
    diag_init(&dl);
    Lexer lex;
    TokenVec toks;
    lexer_init(&lex, str_from_cstr("err.cz"), str_from_cstr(src_c), mode, &dl);
    bool ok = lexer_tokenize_all(&lex, &toks);
    token_vec_destroy(&toks);
    if (!ok || dl.error_count == 0 || dl.items[0].code != expected_code) {
        fprintf(stderr, "FAIL expect CZ%03u for [%s], got count=%zu code=%u\n",
                (unsigned)expected_code, src_c, dl.error_count,
                dl.error_count ? (unsigned)dl.items[0].code : 0u);
        g_fail++;
    } else {
        g_pass++;
    }
    diag_destroy(&dl);
}

static void test_lexer_errors(void) {
    expect_lex_error("@", LEX_MODE_CZ, 1);
    expect_lex_error("#bogus", LEX_MODE_CZ, 1);
    expect_lex_error("\"unterminated\n", LEX_MODE_CZ, 2);
    expect_lex_error("'ab'", LEX_MODE_CZ, 2);
    expect_lex_error("\"\\q\"", LEX_MODE_CZ, 3);
    expect_lex_error("\"\\x4\"", LEX_MODE_CZ, 3);
    expect_lex_error("\"\\u{D800}\"", LEX_MODE_CZ, 3);
    expect_lex_error("/* nested /* unclosed */", LEX_MODE_CZ, 4);
    expect_lex_error("0x", LEX_MODE_CZ, 5);
    expect_lex_error("0b102", LEX_MODE_CZ, 5);
    expect_lex_error("1.5e", LEX_MODE_CZ, 5);
    expect_lex_error("#1234", LEX_MODE_CZI, 5);
}

static void check_reference_file(const char *path, LexerMode mode, bool expect_color, bool expect_interp) {
    size_t len = 0;
    char *raw = read_file_all(path, &len);
    CHECK(raw != NULL);

    DiagList dl;
    diag_init(&dl);
    Lexer lex;
    TokenVec toks;
    lexer_init(&lex, str_from_cstr(path), str_view(raw, len), mode, &dl);
    CHECK(lexer_tokenize_all(&lex, &toks));

    if (diag_has_errors(&dl)) {
        StrBuf out;
        strbuf_init(&out);
        diag_format_all(&dl, &out);
        fprintf(stderr, "Unexpected errors in %s:\n%s", path, out.data);
        strbuf_destroy(&out);
        g_fail++;
    } else {
        bool saw_color = false;
        bool saw_interp = false;
        for (size_t i = 0; i < toks.count; i++) {
            if (toks.items[i].kind == TOK_COLOR) saw_color = true;
            if (toks.items[i].kind == TOK_STRING && toks.items[i].has_interp) saw_interp = true;
        }
        CHECK(saw_color == expect_color);
        CHECK(saw_interp == expect_interp);
        g_pass++;
    }

    token_vec_destroy(&toks);
    diag_destroy(&dl);
    free(raw);
}

static void test_reference_files(void) {
    check_reference_file("examples/hello.cz", LEX_MODE_CZ, false, false);
    check_reference_file("examples/serial_reader.cz", LEX_MODE_CZ, false, true);
    check_reference_file("examples/ui_counter/main.czi", LEX_MODE_CZI, true, false);
    check_reference_file("examples/ui_counter/main.cz", LEX_MODE_CZ, false, true);
}

int main(void) {
    test_arena();
    test_str();
    test_diag_format();
    test_lexer_all_keywords();
    test_lexer_rules_and_edges();
    test_lexer_errors();
    test_reference_files();

    printf("phase1_s1 tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
