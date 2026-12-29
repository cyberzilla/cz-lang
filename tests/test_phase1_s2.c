#include "common/arena.h"
#include "common/diag.h"
#include "common/str.h"
#include "frontend/lexer.h"
#include "frontend/parser.h"
#include "frontend/sema.h"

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

static bool run_frontend(const char *file, const char *src_c, size_t src_len,
                         Arena *arena, DiagList *diags, Program *prog, SemaResult *sema) {
    StrView src = str_view(src_c, src_len);
    Lexer lex;
    TokenVec toks;
    lexer_init(&lex, str_from_cstr(file), src, LEX_MODE_CZ, diags);
    if (!lexer_tokenize_all(&lex, &toks)) return false;
    bool parsed = parse_program(&toks, src, arena, diags, prog);
    token_vec_destroy(&toks);
    if (!parsed) return false;
    return sema_analyze(prog, src, diags, sema);
}

static void expect_error_code(const char *src_c, uint16_t code) {
    Arena arena;
    DiagList diags;
    Program prog;
    SemaResult sema;
    arena_init(&arena, 16u * 1024u);
    diag_init(&diags);
    memset(&prog, 0, sizeof(prog));
    memset(&sema, 0, sizeof(sema));

    bool ok = run_frontend("err.cz", src_c, strlen(src_c), &arena, &diags, &prog, &sema);
    bool found = false;
    for (size_t i = 0; i < diags.count; i++) {
        if (diags.items[i].severity == DIAG_ERROR && diags.items[i].code == code) {
            found = true;
            break;
        }
    }
    if (ok || !found) {
        fprintf(stderr, "FAIL expect CZ%03u for:\n%s\nGot ok=%d count=%zu first=%u\n",
                (unsigned)code, src_c, (int)ok, diags.count,
                diags.count ? (unsigned)diags.items[0].code : 0u);
        g_fail++;
    } else {
        g_pass++;
    }

    sema_result_destroy(&sema);
    diag_destroy(&diags);
    arena_destroy(&arena);
}

static void test_hello_cz_full_frontend(void) {
    /* test_phase1_s2 tests single-file frontend without std.sys module loader. */
    const char *raw =
        "const STD_OUTPUT_HANDLE: u32 = 0xFFFFFFF5\n"
        "extern \"kernel32.dll\" fn GetStdHandle(std_handle: u32) -> ptr\n"
        "extern \"kernel32.dll\" fn WriteFile(h: ptr, buf: ptr, len: u32, written: *u32, ov: ptr) -> bool\n"
        "extern \"kernel32.dll\" fn ExitProcess(code: u32) -> void\n"
        "fn main() -> i32 {\n"
        "    let h = GetStdHandle(STD_OUTPUT_HANDLE)\n"
        "    let msg = \"Halo dari Cz-lang!\\n\"\n"
        "    var written: u32 = 0\n"
        "    let ok = WriteFile(h, msg.ptr as ptr, msg.len as u32, &written, null)\n"
        "    if ok { return 0 }\n"
        "    ExitProcess(1)\n"
        "    return 1\n"
        "}\n";
    size_t len = strlen(raw);

    Arena arena;
    DiagList diags;
    Program prog;
    SemaResult sema;
    arena_init(&arena, 32u * 1024u);
    diag_init(&diags);
    memset(&prog, 0, sizeof(prog));
    memset(&sema, 0, sizeof(sema));

    bool ok = run_frontend("examples/hello_win32_inline.cz", raw, len, &arena, &diags, &prog, &sema);
    if (!ok || diags.error_count != 0 || diags.warn_count != 0) {
        StrBuf out;
        strbuf_init(&out);
        diag_format_all(&diags, &out);
        fprintf(stderr, "hello.cz diagnostics:\n%s", out.data ? out.data : "");
        strbuf_destroy(&out);
    }
    CHECK(ok);
    CHECK(diags.error_count == 0u);
    CHECK(diags.warn_count == 0u);
    CHECK(prog.decl_count == 5u); /* const + 3 extern fn + fn main */
    CHECK(sema.main_sym_id >= 0);

    sema_result_destroy(&sema);
    diag_destroy(&diags);
    arena_destroy(&arena);
    g_pass++;
}

static void test_valid_v01_constructs(void) {
    const char *src =
        "fn main() -> i32 {\n"
        "    return helper(5)\n"
        "}\n"
        "fn helper(n: i32) -> i32 {\n"
        "    var acc: i32 = 0\n"
        "    var i: i32 = 0\n"
        "    while i < n {\n"
        "        i += 1\n"
        "        if i == 2 {\n"
        "            continue\n"
        "        }\n"
        "        acc += i\n"
        "    }\n"
        "    return acc\n"
        "}\n";

    Arena arena;
    DiagList diags;
    Program prog;
    SemaResult sema;
    arena_init(&arena, 16u * 1024u);
    diag_init(&diags);
    memset(&prog, 0, sizeof(prog));
    memset(&sema, 0, sizeof(sema));

    CHECK(run_frontend("ok.cz", src, strlen(src), &arena, &diags, &prog, &sema));
    CHECK(diags.error_count == 0u);
    CHECK(diags.warn_count == 0u);
    CHECK(sema.main_sym_id >= 0);

    sema_result_destroy(&sema);
    diag_destroy(&diags);
    arena_destroy(&arena);
    g_pass++;
}

static void test_precedence_ast(void) {
    const char *src = "fn f() -> i64 { return 1 + 2 * 3 }\n";
    Arena arena;
    DiagList diags;
    Program prog;
    SemaResult sema;
    arena_init(&arena, 16u * 1024u);
    diag_init(&diags);
    memset(&prog, 0, sizeof(prog));
    memset(&sema, 0, sizeof(sema));

    CHECK(run_frontend("prec.cz", src, strlen(src), &arena, &diags, &prog, &sema));
    Stmt *body = prog.decls[0]->as.fn_decl.body;
    Expr *ret = body->as.block.stmts[0]->as.ret.value;
    CHECK(ret->kind == EXPR_BINARY && ret->as.binary.op == TOK_PLUS);
    CHECK(ret->as.binary.rhs->kind == EXPR_BINARY && ret->as.binary.rhs->as.binary.op == TOK_STAR);

    sema_result_destroy(&sema);
    diag_destroy(&diags);
    arena_destroy(&arena);
    g_pass++;
}

static void test_else_newline_and_warning(void) {
    const char *src =
        "fn f(x: bool) -> i32 {\n"
        "    let unused = 42\n"
        "    if x {\n"
        "        return 1\n"
        "    }\n"
        "    else {\n"
        "        return 2\n"
        "    }\n"
        "}\n";
    Arena arena;
    DiagList diags;
    Program prog;
    SemaResult sema;
    arena_init(&arena, 16u * 1024u);
    diag_init(&diags);
    memset(&prog, 0, sizeof(prog));
    memset(&sema, 0, sizeof(sema));

    CHECK(run_frontend("warn.cz", src, strlen(src), &arena, &diags, &prog, &sema));
    CHECK(diags.error_count == 0u);
    bool saw_cz100 = false;
    for (size_t i = 0; i < diags.count; i++) {
        if (diags.items[i].severity == DIAG_WARN && diags.items[i].code == 100) {
            saw_cz100 = true;
        }
    }
    CHECK(saw_cz100);

    sema_result_destroy(&sema);
    diag_destroy(&diags);
    arena_destroy(&arena);
    g_pass++;
}

static void test_error_diagnostics(void) {
    expect_error_code("fn f() -> bool { return 1 < 2 < 3 }\n", 12);
    expect_error_code("fn f() -> i64 { return unknown_var }\n", 20);
    expect_error_code("fn f() -> void { let x: u32 = \"hi\" }\n", 21);
    expect_error_code("fn f() -> void { let x = 1\n let x = 2 }\n", 22);
    expect_error_code("fn f() -> void { let x = 1\n x = 2 }\n", 23);
    expect_error_code("fn g(a: i32) -> void {}\n fn f() -> void { g(1, 2) }\n", 24);
    expect_error_code("fn f(x: bool) -> i32 { if x { return 1 } }\n", 25);
    expect_error_code("fn f() -> void { break }\n", 26);
    expect_error_code("fn f() -> void { let x: Nope = 1 }\n", 27);
    expect_error_code("fn f() -> void { let x: u8 = 300 }\n", 28);
    expect_error_code("fn f() -> void { let x = \"hi\" as u32 }\n", 30);
    expect_error_code("fn f() -> void { let p = &42 }\n", 31);
    expect_error_code("fn f() -> void { let s = \"hi\"\n let z = s.nope }\n", 32);
    expect_error_code("fn main(x: i32) -> void {}\n", 34);
    expect_error_code("fn g(a: i32) -> void {}\nfn f() -> void { g(nope: 1) }\n", 24);
    expect_error_code("extern \"\" fn Bad() -> void\n", 53);
}

int main(void) {
    test_hello_cz_full_frontend();
    test_valid_v01_constructs();
    test_precedence_ast();
    test_else_newline_and_warning();
    test_error_diagnostics();

    printf("phase1_s2 tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
