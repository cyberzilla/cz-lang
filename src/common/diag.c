#include "diag.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_init(DiagList *list) {
    arena_init(&list->arena, 8u * 1024u);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
    list->error_count = 0;
    list->warn_count = 0;
}

void diag_destroy(DiagList *list) {
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
    list->error_count = 0;
    list->warn_count = 0;
    arena_destroy(&list->arena);
}

void diag_clear(DiagList *list) {
    list->count = 0;
    list->error_count = 0;
    list->warn_count = 0;
    arena_reset(&list->arena);
}

static bool find_line_bounds(StrView src, uint32_t target_line, size_t *out_start, size_t *out_end);

static bool diag_push(
    DiagList *list,
    DiagSeverity severity,
    uint16_t code,
    SourceSpan span,
    StrView source_text,
    const char *fmt,
    va_list args
) {
    if (list->count == list->cap) {
        size_t new_cap = list->cap ? list->cap * 2u : 16u;
        DiagEntry *grown = (DiagEntry *)realloc(list->items, new_cap * sizeof(DiagEntry));
        if (!grown) {
            return false;
        }
        list->items = grown;
        list->cap = new_cap;
    }

    va_list copy;
    va_copy(copy, args);
    int n = vsnprintf(NULL, 0, fmt, args);
    if (n < 0) {
        va_end(copy);
        return false;
    }

    char *msg_buf = (char *)arena_alloc(&list->arena, (size_t)n + 1u, 1u);
    if (!msg_buf) {
        va_end(copy);
        return false;
    }
    vsnprintf(msg_buf, (size_t)n + 1u, fmt, copy);
    va_end(copy);

    if (span.file.len > 0 && span.file.data) {
        char *file_copy = arena_cstrdup(&list->arena, span.file.data, span.file.len);
        if (file_copy) {
            span.file = str_view(file_copy, span.file.len);
        }
    }

    DiagEntry entry;
    entry.severity = severity;
    entry.code = code;
    entry.span = span;
    entry.message = str_view(msg_buf, (size_t)n);
    entry.line_text = str_view("", 0);
    entry.has_line_text = false;
    entry.line_start_offset = 0;

    /* Copy offending line into DiagList.arena immediately so callers may free source buffers safely. */
    size_t ls = 0, le = 0;
    if (find_line_bounds(source_text, span.line, &ls, &le)) {
        size_t llen = le - ls;
        char *lcopy = arena_cstrdup(&list->arena, source_text.data + ls, llen);
        if (lcopy) {
            entry.line_text = str_view(lcopy, llen);
            entry.has_line_text = true;
            entry.line_start_offset = (uint32_t)ls;
        }
    }

    list->items[list->count++] = entry;
    if (severity == DIAG_ERROR) {
        list->error_count++;
    } else {
        list->warn_count++;
    }
    return true;
}

bool diag_report(
    DiagList *list,
    DiagSeverity severity,
    uint16_t code,
    SourceSpan span,
    StrView source_text,
    const char *fmt,
    ...
) {
    va_list args;
    va_start(args, fmt);
    bool ok = diag_push(list, severity, code, span, source_text, fmt, args);
    va_end(args);
    return ok;
}

bool diag_error(
    DiagList *list,
    uint16_t code,
    SourceSpan span,
    StrView source_text,
    const char *fmt,
    ...
) {
    va_list args;
    va_start(args, fmt);
    bool ok = diag_push(list, DIAG_ERROR, code, span, source_text, fmt, args);
    va_end(args);
    return ok;
}

bool diag_warn(
    DiagList *list,
    uint16_t code,
    SourceSpan span,
    StrView source_text,
    const char *fmt,
    ...
) {
    va_list args;
    va_start(args, fmt);
    bool ok = diag_push(list, DIAG_WARN, code, span, source_text, fmt, args);
    va_end(args);
    return ok;
}

bool diag_has_errors(const DiagList *list) {
    return list && list->error_count > 0;
}

static bool find_line_bounds(StrView src, uint32_t target_line, size_t *out_start, size_t *out_end) {
    if (!src.data || target_line == 0) {
        return false;
    }
    uint32_t line = 1;
    size_t start = 0;
    size_t i = 0;
    while (i < src.len && line < target_line) {
        if (src.data[i] == '\n') {
            line++;
            start = i + 1u;
        }
        i++;
    }
    if (line != target_line) {
        return false;
    }
    size_t end = start;
    while (end < src.len && src.data[end] != '\n' && src.data[end] != '\r') {
        end++;
    }
    *out_start = start;
    *out_end = end;
    return true;
}

static uint32_t count_digits(uint32_t v) {
    uint32_t d = 1;
    while (v >= 10u) {
        v /= 10u;
        d++;
    }
    return d;
}

void diag_format_entry(const DiagEntry *entry, StrBuf *out) {
    const char *sev = (entry->severity == DIAG_ERROR) ? "error" : "warn";
    strbuf_push_fmt(out, "%s[CZ%03u]: ", sev, (unsigned)entry->code);
    strbuf_push_view(out, entry->message);
    strbuf_push_char(out, '\n');

    if (entry->span.file.len > 0) {
        strbuf_push_cstr(out, "  --> ");
        strbuf_push_view(out, entry->span.file);
        strbuf_push_fmt(out, ":%u:%u\n", (unsigned)entry->span.line, (unsigned)entry->span.col);
    }

    if (entry->has_line_text) {
        uint32_t width = count_digits(entry->span.line);
        for (uint32_t i = 0; i < width; i++) {
            strbuf_push_char(out, ' ');
        }
        strbuf_push_cstr(out, " |\n");

        strbuf_push_fmt(out, "%u | ", (unsigned)entry->span.line);
        strbuf_push_bytes(out, entry->line_text.data, entry->line_text.len);
        strbuf_push_char(out, '\n');

        for (uint32_t i = 0; i < width; i++) {
            strbuf_push_char(out, ' ');
        }
        strbuf_push_cstr(out, " | ");

        uint32_t caret_col = entry->span.col > 0 ? entry->span.col - 1u : 0;
        for (uint32_t i = 0; i < caret_col; i++) {
            strbuf_push_char(out, ' ');
        }

        uint32_t caret_len = entry->span.len > 0 ? entry->span.len : 1u;
        size_t line_len = entry->line_text.len;
        size_t line_start = entry->line_start_offset;
        size_t line_end = line_start + line_len;
        if (entry->span.offset >= line_start && entry->span.offset <= line_end) {
            size_t avail = line_end - entry->span.offset;
            if (avail > 0 && caret_len > avail) {
                caret_len = (uint32_t)avail;
            }
        } else if (caret_col < line_len && caret_len > line_len - caret_col) {
            caret_len = (uint32_t)(line_len - caret_col);
        }
        for (uint32_t i = 0; i < caret_len; i++) {
            strbuf_push_char(out, '^');
        }
        strbuf_push_char(out, '\n');
    }
}

void diag_format_all(const DiagList *list, StrBuf *out) {
    if (!list) {
        return;
    }
    for (size_t i = 0; i < list->count; i++) {
        diag_format_entry(&list->items[i], out);
    }
}
