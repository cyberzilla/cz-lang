#include "fmt.h"

#include "../common/str.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

static bool fmt_is_cz_file(const char *name) {
    size_t n = strlen(name);
    return (n > 3u && strcmp(name + n - 3u, ".cz") == 0) ||
           (n > 4u && strcmp(name + n - 4u, ".czi") == 0);
}

static char *fmt_read_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long sz = ftell(fp);
    if (sz < 0) { fclose(fp); return NULL; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(fp); return NULL; }
    size_t nr = (sz > 0) ? fread(buf, 1, (size_t)sz, fp) : 0u;
    fclose(fp);
    buf[nr] = '\0';
    *out_len = nr;
    return buf;
}

static bool fmt_write_file(const char *path, const char *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    bool ok = (len == 0u) || (fwrite(data, 1, len, fp) == len);
    if (fclose(fp) != 0) ok = false;
    return ok;
}

/*
 * Deterministic, idempotent formatter for *.cz and *.czi:
 * - Normalizes CRLF -> LF, trims trailing horizontal whitespace per line.
 * - Computes canonical 4-space indentation from brace depth outside strings/chars/comments.
 * - Collapses >= 3 consecutive blank lines down to 1 blank line (keeps readability).
 * - Guarantees a single trailing newline for non-empty files.
 */
static void fmt_buffer(const char *src, size_t len, StrBuf *out) {
    strbuf_init(out);
    int depth = 0;
    bool in_str = false;
    bool in_chr = false;
    bool in_bcmt = false;
    int blank_run = 0;
    size_t i = 0;

    while (i < len) {
        size_t ls = i;
        while (i < len && src[i] != '\n' && src[i] != '\r') i++;
        size_t le = i;
        if (i < len && src[i] == '\r') i++;
        if (i < len && src[i] == '\n') i++;

        /* Trim leading and trailing spaces/tabs. */
        while (ls < le && (src[ls] == ' ' || src[ls] == '\t')) ls++;
        while (le > ls && (src[le - 1u] == ' ' || src[le - 1u] == '\t')) le--;

        if (ls == le) {
            if (out->len > 0 && blank_run < 1) {
                strbuf_push_char(out, '\n');
                blank_run++;
            }
            continue;
        }
        blank_run = 0;

        /* Leading closing brace(s) dedent this line before printing. */
        int lead_close = 0;
        if (!in_str && !in_chr && !in_bcmt) {
            size_t k = ls;
            while (k < le && src[k] == '}') { lead_close++; k++; }
        }
        int indent = depth - lead_close;
        if (indent < 0) indent = 0;

        for (int s = 0; s < indent * 4; s++) strbuf_push_char(out, ' ');
        strbuf_push_bytes(out, src + ls, le - ls);
        strbuf_push_char(out, '\n');

        /* Scan line to update brace depth & lexical state. */
        bool in_lcmt = false;
        for (size_t j = ls; j < le; j++) {
            char c = src[j];
            char nx = (j + 1u < le) ? src[j + 1u] : '\0';
            if (in_bcmt) {
                if (c == '*' && nx == '/') { in_bcmt = false; j++; }
                continue;
            }
            if (in_lcmt) break;
            if (in_str) {
                if (c == '\\' && j + 1u < le) { j++; continue; }
                if (c == '"') in_str = false;
                continue;
            }
            if (in_chr) {
                if (c == '\\' && j + 1u < le) { j++; continue; }
                if (c == '\'') in_chr = false;
                continue;
            }
            if (c == '/' && nx == '/') { in_lcmt = true; break; }
            if (c == '/' && nx == '*') { in_bcmt = true; j++; continue; }
            if (c == '"') { in_str = true; continue; }
            if (c == '\'') { in_chr = true; continue; }
            if (c == '{') depth++;
            else if (c == '}' && depth > 0) depth--;
        }
    }
    /* Trim extra trailing blank lines, leaving exactly one '\n' for non-empty content. */
    while (out->len >= 2u && out->data[out->len - 1u] == '\n' && out->data[out->len - 2u] == '\n') {
        out->len--;
        out->data[out->len] = '\0';
    }
}

static int fmt_one_file(const char *path, bool check_only, int *changed_out, int *total_out) {
    size_t len = 0;
    char *src = fmt_read_file(path, &len);
    if (!src) {
        fprintf(stderr, "error[CZ073]: gagal membaca file untuk fmt: %s\n", path);
        return 1;
    }
    StrBuf formatted;
    fmt_buffer(src, len, &formatted);
    (*total_out)++;
    bool differs = (formatted.len != len) || (len > 0 && memcmp(src, formatted.data, len) != 0);
    int rc = 0;
    if (differs) {
        (*changed_out)++;
        if (check_only) {
            printf("FMT_DIFF:%s\n", path);
        } else if (!fmt_write_file(path, formatted.data, formatted.len)) {
            fprintf(stderr, "error[CZ073]: gagal menulis file terformat: %s\n", path);
            rc = 1;
        }
    }
    strbuf_destroy(&formatted);
    free(src);
    return rc;
}

static int fmt_walk(const char *path, bool check_only, int *changed_out, int *total_out) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "error[CZ073]: path tidak ditemukan: %s\n", path);
        return 1;
    }
    if ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return fmt_one_file(path, check_only, changed_out, total_out);
    }
    StrBuf pat; strbuf_init(&pat);
    strbuf_push_fmt(&pat, "%s\\*", path);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat.data, &fd);
    strbuf_destroy(&pat);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int rc = 0;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        StrBuf child; strbuf_init(&child);
        strbuf_push_fmt(&child, "%s/%s", path, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (fmt_walk(child.data, check_only, changed_out, total_out) != 0) rc = 1;
        } else if (fmt_is_cz_file(fd.cFileName)) {
            if (fmt_one_file(child.data, check_only, changed_out, total_out) != 0) rc = 1;
        }
        strbuf_destroy(&child);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return rc;
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        fprintf(stderr, "error[CZ073]: path tidak ditemukan: %s\n", path);
        return 1;
    }
    if (!S_ISDIR(st.st_mode)) {
        return fmt_one_file(path, check_only, changed_out, total_out);
    }
    DIR *d = opendir(path);
    if (!d) return 0;
    int rc = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        StrBuf child; strbuf_init(&child);
        strbuf_push_fmt(&child, "%s/%s", path, de->d_name);
        struct stat cst;
        if (stat(child.data, &cst) == 0) {
            if (S_ISDIR(cst.st_mode)) {
                if (fmt_walk(child.data, check_only, changed_out, total_out) != 0) rc = 1;
            } else if (fmt_is_cz_file(de->d_name)) {
                if (fmt_one_file(child.data, check_only, changed_out, total_out) != 0) rc = 1;
            }
        }
        strbuf_destroy(&child);
    }
    closedir(d);
    return rc;
#endif
}

int driver_fmt(const char *path, bool check_only) {
    const char *target = path ? path : ".";
    int changed = 0, total = 0;
    int rc = fmt_walk(target, check_only, &changed, &total);
    if (rc != 0) return 1;
    if (check_only) {
        if (changed > 0) {
            printf("FMT_CHECK_FAIL:files=%d,diff=%d\n", total, changed);
            return 1;
        }
        printf("FMT_CHECK_OK:files=%d\n", total);
        return 0;
    }
    printf("FMT_OK:files=%d,changed=%d\n", total, changed);
    return 0;
}
