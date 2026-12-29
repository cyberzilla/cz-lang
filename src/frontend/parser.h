#ifndef CZ_FRONTEND_PARSER_H
#define CZ_FRONTEND_PARSER_H

#include "../common/arena.h"
#include "../common/diag.h"
#include "ast.h"
#include "lexer.h"

#include <stdbool.h>

typedef struct TargetInfo {
    const char *os;   /* e.g. "windows", "linux" */
    const char *arch; /* e.g. "x86_64", "arm64" */
} TargetInfo;

bool parse_program_for_target(
    const TokenVec *tokens,
    StrView source_text,
    TargetInfo target,
    Arena *arena,
    DiagList *diags,
    Program *out_program
);

bool parse_program(
    const TokenVec *tokens,
    StrView source_text,
    Arena *arena,
    DiagList *diags,
    Program *out_program
);

#endif /* CZ_FRONTEND_PARSER_H */
