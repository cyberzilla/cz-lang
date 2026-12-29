#include "../src/common/arena.h"
#include "../src/common/diag.h"
#include "../src/common/str.h"
#include "../src/frontend/czi_parser.h"
#include "../src/frontend/lexer.h"
#include "../src/frontend/parser.h"
#include "../src/frontend/sema.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t g_rng = 0x9E3779B97F4A7C15ULL;
static uint32_t xorshift32(void) {
    uint64_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    g_rng = x;
    return (uint32_t)(x & 0xFFFFFFFFu);
}

static const char *TOKENS[] = {
    "fn ", "let ", "var ", "struct ", "enum ", "match ", "if ", "else ",
    "while ", "for ", "in ", "return ", "defer ", "async ", "await ",
    "trait ", "impl ", "window ", "column ", "row ", "button(", "label(",
    "a", "b", "0", "123", "3.14", "\"hi\"", "#fff000", "{", "}", "(", ")",
    "[", "]", "<", ">", ":", ",", "=", "==", "=>", "..", "+", "-", "*",
    "/", "&", "|", "^", "~", "!", "\n", ";", " "
};

int main(void) {
    const int ITERS = 5000;
    char buf[512];
    const size_t ntok = sizeof(TOKENS) / sizeof(TOKENS[0]);

    for (int it = 0; it < ITERS; it++) {
        size_t pos = 0;
        int pieces = (int)(xorshift32() % 28u) + 1;
        for (int p = 0; p < pieces && pos + 16u < sizeof(buf); p++) {
            const char *t = TOKENS[xorshift32() % ntok];
            size_t tl = strlen(t);
            memcpy(buf + pos, t, tl);
            pos += tl;
        }
        buf[pos] = '\0';

        Arena arena; DiagList diags; TokenVec toks;
        arena_init(&arena, 16u * 1024u);
        diag_init(&diags);
        memset(&toks, 0, sizeof(toks));

        StrView fv = str_from_cstr("fuzz.cz");
        StrView sv = str_view(buf, pos);
        Lexer lx;
        lexer_init(&lx, fv, sv, LEX_MODE_CZ, &diags);
        if (lexer_tokenize_all(&lx, &toks) && !diag_has_errors(&diags)) {
            Program prog;
            memset(&prog, 0, sizeof(prog));
            TargetInfo ti = { "windows", "x86_64" };
            if (parse_program_for_target(&toks, sv, ti, &arena, &diags, &prog) && !diag_has_errors(&diags)) {
                SemaResult sema;
                memset(&sema, 0, sizeof(sema));
                (void)sema_analyze(&prog, sv, &diags, &sema);
                sema_result_destroy(&sema);
            }
        }
        token_vec_destroy(&toks);
        diag_destroy(&diags);
        arena_destroy(&arena);

        /* Also fuzz .czi parser */
        arena_init(&arena, 8u * 1024u);
        diag_init(&diags);
        CziDoc doc;
        memset(&doc, 0, sizeof(doc));
        (void)parse_czi(str_from_cstr("fuzz.czi"), sv, &arena, &diags, &doc);
        diag_destroy(&diags);
        arena_destroy(&arena);
    }

    printf("fuzz tests: %d passed, 0 failed\n", ITERS * 2);
    return 0;
}
