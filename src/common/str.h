#ifndef CZ_COMMON_STR_H
#define CZ_COMMON_STR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct StrView {
    const char *data;
    size_t len;
} StrView;

typedef struct StrBuf {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

StrView str_view(const char *data, size_t len);
StrView str_from_cstr(const char *cstr);
bool str_eq(StrView a, StrView b);
bool str_eq_cstr(StrView a, const char *cstr);
bool str_starts_with(StrView s, StrView prefix);
bool str_ends_with(StrView s, StrView suffix);
StrView str_slice(StrView s, size_t start, size_t end);
uint64_t str_hash(StrView s);

void strbuf_init(StrBuf *sb);
void strbuf_destroy(StrBuf *sb);
void strbuf_clear(StrBuf *sb);
bool strbuf_reserve(StrBuf *sb, size_t additional);
bool strbuf_push_char(StrBuf *sb, char c);
bool strbuf_push_bytes(StrBuf *sb, const char *data, size_t len);
bool strbuf_push_cstr(StrBuf *sb, const char *cstr);
bool strbuf_push_view(StrBuf *sb, StrView view);
bool strbuf_push_fmt(StrBuf *sb, const char *fmt, ...);
StrView strbuf_view(const StrBuf *sb);

bool cz_parse_int_checked(const char *s, int *out);

#endif /* CZ_COMMON_STR_H */
