#ifndef CZ_COMMON_DIAG_H
#define CZ_COMMON_DIAG_H

#include "arena.h"
#include "str.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum DiagSeverity {
    DIAG_ERROR = 0,
    DIAG_WARN = 1
} DiagSeverity;

typedef struct SourceSpan {
    StrView file;
    uint32_t line;    /* 1-based */
    uint32_t col;     /* 1-based (UTF-8 codepoint column) */
    uint32_t offset;  /* byte offset from start of source */
    uint32_t len;     /* byte length for caret underline */
} SourceSpan;

typedef struct DiagEntry {
    DiagSeverity severity;
    uint16_t code;       /* numeric CZxxx code, e.g. 21 -> CZ021 */
    SourceSpan span;
    StrView message;
    StrView line_text;   /* owned copy of the offending source line inside DiagList.arena */
    bool has_line_text;
    uint32_t line_start_offset;
} DiagEntry;

typedef struct DiagList {
    Arena arena;
    DiagEntry *items;
    size_t count;
    size_t cap;
    size_t error_count;
    size_t warn_count;
} DiagList;

void diag_init(DiagList *list);
void diag_destroy(DiagList *list);
void diag_clear(DiagList *list);

bool diag_report(
    DiagList *list,
    DiagSeverity severity,
    uint16_t code,
    SourceSpan span,
    StrView source_text,
    const char *fmt,
    ...
);

bool diag_error(
    DiagList *list,
    uint16_t code,
    SourceSpan span,
    StrView source_text,
    const char *fmt,
    ...
);

bool diag_warn(
    DiagList *list,
    uint16_t code,
    SourceSpan span,
    StrView source_text,
    const char *fmt,
    ...
);

bool diag_has_errors(const DiagList *list);
void diag_format_entry(const DiagEntry *entry, StrBuf *out);
void diag_format_all(const DiagList *list, StrBuf *out);

#endif /* CZ_COMMON_DIAG_H */
