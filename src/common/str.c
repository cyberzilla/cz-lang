#include "str.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

StrView str_view(const char *data, size_t len) {
    StrView v = { data, len };
    return v;
}

StrView str_from_cstr(const char *cstr) {
    if (!cstr) {
        StrView empty = { "", 0 };
        return empty;
    }
    StrView v = { cstr, strlen(cstr) };
    return v;
}

bool str_eq(StrView a, StrView b) {
    if (a.len != b.len) {
        return false;
    }
    if (a.len == 0) {
        return true;
    }
    return memcmp(a.data, b.data, a.len) == 0;
}

bool str_eq_cstr(StrView a, const char *cstr) {
    return str_eq(a, str_from_cstr(cstr));
}

bool str_starts_with(StrView s, StrView prefix) {
    if (prefix.len > s.len) {
        return false;
    }
    if (prefix.len == 0) {
        return true;
    }
    return memcmp(s.data, prefix.data, prefix.len) == 0;
}

bool str_ends_with(StrView s, StrView suffix) {
    if (suffix.len > s.len) {
        return false;
    }
    if (suffix.len == 0) {
        return true;
    }
    return memcmp(s.data + (s.len - suffix.len), suffix.data, suffix.len) == 0;
}

StrView str_slice(StrView s, size_t start, size_t end) {
    if (start > s.len) {
        start = s.len;
    }
    if (end > s.len) {
        end = s.len;
    }
    if (end < start) {
        end = start;
    }
    StrView out = { s.data + start, end - start };
    return out;
}

/* FNV-1a 64-bit hash for symbol interning tables. */
uint64_t str_hash(StrView s) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < s.len; i++) {
        h ^= (uint64_t)(unsigned char)s.data[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

void strbuf_init(StrBuf *sb) {
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

void strbuf_destroy(StrBuf *sb) {
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

void strbuf_clear(StrBuf *sb) {
    sb->len = 0;
    if (sb->data) {
        sb->data[0] = '\0';
    }
}

bool strbuf_reserve(StrBuf *sb, size_t additional) {
    if (additional > SIZE_MAX - sb->len - 1u) {
        return false;
    }
    size_t needed = sb->len + additional + 1u;
    if (needed <= sb->cap) {
        return true;
    }
    size_t new_cap = sb->cap ? sb->cap : 64u;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = needed;
            break;
        }
        new_cap *= 2u;
    }
    char *grown = (char *)realloc(sb->data, new_cap);
    if (!grown) {
        return false;
    }
    sb->data = grown;
    sb->cap = new_cap;
    return true;
}

bool strbuf_push_char(StrBuf *sb, char c) {
    if (!strbuf_reserve(sb, 1u)) {
        return false;
    }
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
    return true;
}

bool strbuf_push_bytes(StrBuf *sb, const char *data, size_t len) {
    if (len == 0) {
        return true;
    }
    if (!strbuf_reserve(sb, len)) {
        return false;
    }
    memcpy(sb->data + sb->len, data, len);
    sb->len += len;
    sb->data[sb->len] = '\0';
    return true;
}

bool strbuf_push_cstr(StrBuf *sb, const char *cstr) {
    if (!cstr) {
        return true;
    }
    return strbuf_push_bytes(sb, cstr, strlen(cstr));
}

bool strbuf_push_view(StrBuf *sb, StrView view) {
    return strbuf_push_bytes(sb, view.data, view.len);
}

bool strbuf_push_fmt(StrBuf *sb, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int n = vsnprintf(NULL, 0, fmt, args);
    va_end(args);

    if (n < 0) {
        va_end(copy);
        return false;
    }
    if (!strbuf_reserve(sb, (size_t)n)) {
        va_end(copy);
        return false;
    }
    vsnprintf(sb->data + sb->len, (size_t)n + 1u, fmt, copy);
    va_end(copy);
    sb->len += (size_t)n;
    return true;
}

StrView strbuf_view(const StrBuf *sb) {
    StrView v = { sb->data ? sb->data : "", sb->len };
    return v;
}

bool cz_parse_int_checked(const char *s, int *out) {
    if (!s || !out) return false;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    if (*s == '\0') return false;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || errno == ERANGE || v < INT_MIN || v > INT_MAX) return false;
    *out = (int)v;
    return true;
}
