#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "tools_extra.h"
#include "build.h"
#include "embedded_android_host.h"
#include "../common/str.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

static char *te_read_file(const char *path, size_t *out_len) {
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
    if (nr != (size_t)sz) { free(buf); return NULL; }
    buf[nr] = '\0';
    *out_len = nr;
    return buf;
}

static bool te_write_output(const char *out_path, const StrBuf *sb) {
    if (!out_path) {
        if (sb->data && sb->len > 0) fwrite(sb->data, 1, sb->len, stdout);
        return true;
    }
    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        fprintf(stderr, "error[CZ074]: gagal membuka file output '%s'\n", out_path);
        return false;
    }
    bool ok = (sb->len == 0) || (fwrite(sb->data, 1, sb->len, fp) == sb->len);
    if (fclose(fp) != 0) ok = false;
    return ok;
}

static int te_cmp_cstr_ptr(const void *a, const void *b) {
    const char *const *sa = (const char *const *)a;
    const char *const *sb = (const char *const *)b;
    return strcmp(*sa, *sb);
}

static bool te_ends_with(const char *s, const char *sfx) {
    size_t ls = strlen(s), lf = strlen(sfx);
    return ls >= lf && strcmp(s + ls - lf, sfx) == 0;
}

static bool te_starts_with(const char *s, const char *pfx) {
    return strncmp(s, pfx, strlen(pfx)) == 0;
}

/* =============================== cz doc =============================== */

static bool doc_is_decl_line(const char *s, size_t n) {
    static const char *const kws[] = {
        "fn ", "async fn ", "struct ", "packed struct ", "enum ", "const ", "trait ", "extern "
    };
    for (size_t k = 0; k < sizeof(kws) / sizeof(kws[0]); k++) {
        size_t kl = strlen(kws[k]);
        if (n >= kl && memcmp(s, kws[k], kl) == 0) return true;
    }
    return false;
}

static void doc_emit_file(const char *path, StrBuf *md) {
    size_t len = 0;
    char *src = te_read_file(path, &len);
    if (!src) return;

    strbuf_push_fmt(md, "## `%s`\n\n", path);

    StrBuf pending;
    strbuf_init(&pending);
    bool first_line = true;
    size_t items = 0;
    size_t i = 0;
    while (i < len) {
        size_t ls = i;
        while (i < len && src[i] != '\n' && src[i] != '\r') i++;
        size_t le = i;
        if (i < len && src[i] == '\r') i++;
        if (i < len && src[i] == '\n') i++;

        while (ls < le && (src[ls] == ' ' || src[ls] == '\t')) ls++;
        while (le > ls && (src[le - 1u] == ' ' || src[le - 1u] == '\t')) le--;
        size_t n = le - ls;
        const char *p = src + ls;

        if (first_line && n >= 2u && p[0] == '/' && p[1] == '/' && !(n >= 3u && p[2] == '/')) {
            const char *txt = p + 2u;
            size_t tl = n - 2u;
            while (tl > 0 && *txt == ' ') { txt++; tl--; }
            strbuf_push_bytes(md, txt, tl);
            strbuf_push_cstr(md, "\n\n");
            first_line = false;
            continue;
        }
        first_line = false;

        if (n >= 3u && p[0] == '/' && p[1] == '/' && p[2] == '/') {
            const char *txt = p + 3u;
            size_t tl = n - 3u;
            if (tl > 0 && *txt == ' ') { txt++; tl--; }
            strbuf_push_bytes(&pending, txt, tl);
            strbuf_push_char(&pending, '\n');
            continue;
        }
        if (n == 0) {
            strbuf_clear(&pending);
            continue;
        }
        if (doc_is_decl_line(p, n)) {
            size_t sig_end = n;
            for (size_t k = 0; k < n; k++) {
                if (p[k] == '{') { sig_end = k; break; }
            }
            while (sig_end > 0 && (p[sig_end - 1u] == ' ' || p[sig_end - 1u] == '\t')) sig_end--;
            strbuf_push_cstr(md, "```cz\n");
            strbuf_push_bytes(md, p, sig_end);
            strbuf_push_cstr(md, "\n```\n");
            if (pending.len > 0) {
                strbuf_push_bytes(md, pending.data, pending.len);
            }
            strbuf_push_char(md, '\n');
            items++;
        }
        strbuf_clear(&pending);
    }
    if (items == 0) strbuf_push_cstr(md, "_No top-level declarations found._\n\n");
    strbuf_destroy(&pending);
    free(src);
}

static bool doc_is_dir(const char *path) {
#ifdef _WIN32
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

int driver_doc(int argc, const char *const *argv) {
    const char *input = "std";
    const char *out_path = NULL;
    for (int i = 0; i < argc; i++) {
        if (te_starts_with(argv[i], "--out=")) out_path = argv[i] + 6;
        else if (te_starts_with(argv[i], "-o=")) out_path = argv[i] + 3;
        else if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "error[CZ072]: -o membutuhkan path\n"); return 1; }
            out_path = argv[++i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "error[CZ072]: flag doc tidak dikenal: %s\n", argv[i]);
            return 1;
        } else {
            input = argv[i];
        }
    }

    StrBuf md;
    strbuf_init(&md);
    strbuf_push_cstr(&md, "# Cz-lang API Documentation\n\n");

    if (doc_is_dir(input)) {
        char **files = NULL;
        size_t count = 0, cap = 0;
#ifdef _WIN32
        StrBuf pat;
        strbuf_init(&pat);
        strbuf_push_fmt(&pat, "%s\\*.cz", input);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pat.data, &fd);
        strbuf_destroy(&pat);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
                if (!te_ends_with(fd.cFileName, ".cz")) continue;
                size_t pl = strlen(input) + 1u + strlen(fd.cFileName) + 1u;
                char *full = (char *)malloc(pl);
                if (!full) break;
                snprintf(full, pl, "%s/%s", input, fd.cFileName);
                if (count == cap) {
                    size_t nc = cap ? cap * 2u : 16u;
                    char **nf = (char **)realloc(files, nc * sizeof(char *));
                    if (!nf) { free(full); break; }
                    files = nf; cap = nc;
                }
                files[count++] = full;
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
#else
        DIR *d = opendir(input);
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (!te_ends_with(ent->d_name, ".cz")) continue;
                size_t pl = strlen(input) + 1u + strlen(ent->d_name) + 1u;
                char *full = (char *)malloc(pl);
                if (!full) break;
                snprintf(full, pl, "%s/%s", input, ent->d_name);
                if (count == cap) {
                    size_t nc = cap ? cap * 2u : 16u;
                    char **nf = (char **)realloc(files, nc * sizeof(char *));
                    if (!nf) { free(full); break; }
                    files = nf; cap = nc;
                }
                files[count++] = full;
            }
            closedir(d);
        }
#endif
        if (count > 1u) qsort(files, count, sizeof(char *), te_cmp_cstr_ptr);
        for (size_t i = 0; i < count; i++) {
            doc_emit_file(files[i], &md);
            free(files[i]);
        }
        free(files);
        if (count == 0) {
            fprintf(stderr, "error[CZ074]: tidak ada file .cz di '%s'\n", input);
            strbuf_destroy(&md);
            return 1;
        }
    } else {
        FILE *chk = fopen(input, "rb");
        if (!chk) {
            fprintf(stderr, "error[CZ074]: file tidak ditemukan: '%s'\n", input);
            strbuf_destroy(&md);
            return 1;
        }
        fclose(chk);
        doc_emit_file(input, &md);
    }

    bool ok = te_write_output(out_path, &md);
    strbuf_destroy(&md);
    return ok ? 0 : 1;
}

/* =============================== cz bench =============================== */

static int te_cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da < db) ? -1 : (da > db ? 1 : 0);
}

static bool te_run_exe_timed(const char *exe_path, double *out_ms, int *out_rc) {
#ifdef _WIN32
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "\"%s\"", exe_path);
    QueryPerformanceCounter(&t0);
    if (!CreateProcessA(exe_path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    QueryPerformanceCounter(&t1);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    *out_ms = ((double)(t1.QuadPart - t0.QuadPart) * 1000.0) / (double)freq.QuadPart;
    *out_rc = (int)code;
    return true;
#else
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        char *const args[2] = { (char *)exe_path, NULL };
        execv(exe_path, args);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return false;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    *out_ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1000000.0;
    *out_rc = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    return true;
#endif
}

int driver_bench(int argc, const char *const *argv) {
    const char *input = NULL;
    int iters = 7;
    int warmup = 1;
    int opt = 2;
#ifdef _WIN32
    const char *target = "win-x64";
#else
    const char *target = "linux-x64";
#endif
    for (int i = 0; i < argc; i++) {
        if (te_starts_with(argv[i], "--iters=")) {
            char *endp = NULL;
            long v = strtol(argv[i] + 8, &endp, 10);
            if (!endp || *endp != '\0' || v < 1 || v > 200) {
                fprintf(stderr, "error[CZ072]: --iters harus di antara 1..200\n");
                return 1;
            }
            iters = (int)v;
        } else if (te_starts_with(argv[i], "--warmup=")) {
            char *endp = NULL;
            long v = strtol(argv[i] + 9, &endp, 10);
            if (!endp || *endp != '\0' || v < 0 || v > 20) {
                fprintf(stderr, "error[CZ072]: --warmup harus di antara 0..20\n");
                return 1;
            }
            warmup = (int)v;
        } else if (te_starts_with(argv[i], "--opt=")) {
            const char *ov = argv[i] + 6;
            if (strcmp(ov, "0") == 0) opt = 0;
            else if (strcmp(ov, "1") == 0) opt = 1;
            else if (strcmp(ov, "2") == 0 || strcmp(ov, "s") == 0 || strcmp(ov, "z") == 0) opt = 2;
            else if (strcmp(ov, "3") == 0) opt = 3;
            else { fprintf(stderr, "error[CZ072]: --opt tidak valid: %s\n", ov); return 1; }
        } else if (te_starts_with(argv[i], "--target=")) {
            target = argv[i] + 9;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "error[CZ072]: flag bench tidak dikenal: %s\n", argv[i]);
            return 1;
        } else {
            input = argv[i];
        }
    }
    if (!input) {
        fprintf(stderr, "error[CZ072]: pemakaian: cz bench <file.cz> [--iters=N] [--warmup=W] [--opt=0|1|2|3]\n");
        return 1;
    }

    char out_exe[512];
#ifdef _WIN32
    const char *tmp = getenv("TEMP");
    if (!tmp) tmp = ".";
    snprintf(out_exe, sizeof(out_exe), "%s\\cz_bench_%lu.exe", tmp, (unsigned long)GetCurrentProcessId());
#else
    snprintf(out_exe, sizeof(out_exe), "/tmp/cz_bench_%ld", (long)getpid());
#endif

    BuildOptions bopts;
    memset(&bopts, 0, sizeof(bopts));
    bopts.cmd = CMD_BUILD;
    bopts.input_path = input;
    bopts.out_path = out_exe;
    bopts.target = target;
    bopts.asm_tool = ASM_TOOL_DIRECT;
    bopts.subsystem = SUBSYSTEM_CONSOLE;
    bopts.opt_level = opt;
    bopts.opt_explicit = true;
    bopts.no_rsrc = true;
    bopts.rsrc_explicit = true;

    if (driver_execute(&bopts) != 0) {
        remove(out_exe);
        return 1;
    }

    for (int w = 0; w < warmup; w++) {
        double dummy = 0.0;
        int rc = 0;
        if (!te_run_exe_timed(out_exe, &dummy, &rc) || rc != 0) {
            fprintf(stderr, "error[CZ074]: warmup benchmark gagal (rc=%d)\n", rc);
            remove(out_exe);
            return 1;
        }
    }

    double *times = (double *)calloc((size_t)iters, sizeof(double));
    if (!times) { remove(out_exe); return 1; }
    double sum = 0.0;
    for (int k = 0; k < iters; k++) {
        int rc = 0;
        if (!te_run_exe_timed(out_exe, &times[k], &rc) || rc != 0) {
            fprintf(stderr, "error[CZ074]: eksekusi benchmark #%d gagal (rc=%d)\n", k + 1, rc);
            free(times);
            remove(out_exe);
            return 1;
        }
        sum += times[k];
    }
    qsort(times, (size_t)iters, sizeof(double), te_cmp_double);
    double mn = times[0];
    double mx = times[iters - 1];
    double med = times[iters / 2];
    int p95_idx = (iters * 95) / 100;
    if (p95_idx >= iters) p95_idx = iters - 1;
    double p95 = times[p95_idx];
    double mean = sum / (double)iters;

    printf("bench %s (opt=%d, iters=%d, warmup=%d): min=%.3fms median=%.3fms p95=%.3fms max=%.3fms mean=%.3fms\n",
           input, opt, iters, warmup, mn, med, p95, mx, mean);

    free(times);
    remove(out_exe);
    return 0;
}

/* =============================== cz bindgen-c =============================== */

typedef struct BgTypedef {
    char alias[64];
    char cz_type[64];
} BgTypedef;

static void bg_trim(char *s) {
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1u])) s[--n] = '\0';
    size_t st = 0;
    while (s[st] && isspace((unsigned char)s[st])) st++;
    if (st > 0) memmove(s, s + st, n - st + 1u);
}

static void bg_strip_comments(const char *src, size_t len, StrBuf *out) {
    bool in_str = false, in_chr = false, in_blk = false, in_line = false;
    for (size_t i = 0; i < len; i++) {
        char c = src[i];
        char nx = (i + 1u < len) ? src[i + 1u] : '\0';
        if (in_blk) {
            if (c == '*' && nx == '/') { in_blk = false; i++; }
            else if (c == '\n') strbuf_push_char(out, '\n');
            continue;
        }
        if (in_line) {
            if (c == '\n') { in_line = false; strbuf_push_char(out, '\n'); }
            continue;
        }
        if (in_str) {
            strbuf_push_char(out, c);
            if (c == '\\' && i + 1u < len) { strbuf_push_char(out, src[++i]); }
            else if (c == '"') in_str = false;
            continue;
        }
        if (in_chr) {
            strbuf_push_char(out, c);
            if (c == '\\' && i + 1u < len) { strbuf_push_char(out, src[++i]); }
            else if (c == '\'') in_chr = false;
            continue;
        }
        if (c == '/' && nx == '*') { in_blk = true; i++; continue; }
        if (c == '/' && nx == '/') { in_line = true; i++; continue; }
        if (c == '"') in_str = true;
        else if (c == '\'') in_chr = true;
        strbuf_push_char(out, c);
    }
}

static void bg_map_type(const char *raw, const BgTypedef *tds, size_t td_cnt, char *out, size_t out_sz) {
    char tmp[128];
    size_t len = strlen(raw);
    if (len >= sizeof(tmp)) len = sizeof(tmp) - 1u;
    memcpy(tmp, raw, len);
    tmp[len] = '\0';
    bg_trim(tmp);

    int ptr_depth = 0;
    while (strlen(tmp) > 0 && tmp[strlen(tmp) - 1u] == '*') {
        ptr_depth++;
        tmp[strlen(tmp) - 1u] = '\0';
        bg_trim(tmp);
    }

    /* Drop leading const/volatile/restrict qualifiers. */
    for (;;) {
        if (te_starts_with(tmp, "const ")) memmove(tmp, tmp + 6, strlen(tmp + 6) + 1u);
        else if (te_starts_with(tmp, "volatile ")) memmove(tmp, tmp + 9, strlen(tmp + 9) + 1u);
        else if (te_starts_with(tmp, "restrict ")) memmove(tmp, tmp + 9, strlen(tmp + 9) + 1u);
        else break;
        bg_trim(tmp);
    }
    /* Collapse trailing const (e.g. "char const"). */
    size_t tl = strlen(tmp);
    if (tl > 6u && strcmp(tmp + tl - 6u, " const") == 0) { tmp[tl - 6u] = '\0'; bg_trim(tmp); }
    if (te_starts_with(tmp, "struct ")) memmove(tmp, tmp + 7, strlen(tmp + 7) + 1u);
    bg_trim(tmp);

    const char *base = NULL;
    if (strcmp(tmp, "void") == 0) base = (ptr_depth > 0) ? "u8" : "void";
    else if (strcmp(tmp, "bool") == 0 || strcmp(tmp, "_Bool") == 0) base = "bool";
    else if (strcmp(tmp, "char") == 0 || strcmp(tmp, "unsigned char") == 0) base = "u8";
    else if (strcmp(tmp, "signed char") == 0 || strcmp(tmp, "int8_t") == 0) base = "i8";
    else if (strcmp(tmp, "uint8_t") == 0) base = "u8";
    else if (strcmp(tmp, "short") == 0 || strcmp(tmp, "short int") == 0 || strcmp(tmp, "int16_t") == 0) base = "i16";
    else if (strcmp(tmp, "unsigned short") == 0 || strcmp(tmp, "uint16_t") == 0) base = "u16";
    else if (strcmp(tmp, "int") == 0 || strcmp(tmp, "signed int") == 0 || strcmp(tmp, "int32_t") == 0) base = "i32";
    else if (strcmp(tmp, "unsigned") == 0 || strcmp(tmp, "unsigned int") == 0 || strcmp(tmp, "uint32_t") == 0) base = "u32";
    else if (strcmp(tmp, "long long") == 0 || strcmp(tmp, "long long int") == 0 || strcmp(tmp, "int64_t") == 0 || strcmp(tmp, "long") == 0) base = "i64";
    else if (strcmp(tmp, "unsigned long long") == 0 || strcmp(tmp, "uint64_t") == 0 || strcmp(tmp, "unsigned long") == 0) base = "u64";
    else if (strcmp(tmp, "size_t") == 0 || strcmp(tmp, "uintptr_t") == 0) base = "usize";
    else if (strcmp(tmp, "ssize_t") == 0 || strcmp(tmp, "intptr_t") == 0 || strcmp(tmp, "ptrdiff_t") == 0) base = "isize";
    else if (strcmp(tmp, "float") == 0) base = "f32";
    else if (strcmp(tmp, "double") == 0) base = "f64";
    else {
        for (size_t i = 0; i < td_cnt; i++) {
            if (strcmp(tds[i].alias, tmp) == 0) { base = tds[i].cz_type; break; }
        }
        if (!base) base = (ptr_depth > 0) ? "u8" : "i64";
    }

    size_t pos = 0;
    for (int p = 0; p < ptr_depth && pos + 1u < out_sz; p++) out[pos++] = '*';
    size_t bl = strlen(base);
    if (pos + bl >= out_sz) bl = out_sz - pos - 1u;
    memcpy(out + pos, base, bl);
    out[pos + bl] = '\0';
}

static bool bg_is_ident_char(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

static bool bg_parse_int_define(const char *val, char *out, size_t out_sz) {
    char tmp[64];
    size_t n = strlen(val);
    if (n == 0 || n >= sizeof(tmp)) return false;
    memcpy(tmp, val, n + 1u);
    bg_trim(tmp);
    while (tmp[0] == '(' && tmp[strlen(tmp) - 1u] == ')') {
        tmp[strlen(tmp) - 1u] = '\0';
        memmove(tmp, tmp + 1, strlen(tmp));
        bg_trim(tmp);
    }
    n = strlen(tmp);
    while (n > 0 && (tmp[n - 1u] == 'U' || tmp[n - 1u] == 'u' || tmp[n - 1u] == 'L' || tmp[n - 1u] == 'l')) {
        tmp[--n] = '\0';
    }
    if (n == 0) return false;
    size_t k = (tmp[0] == '-') ? 1u : 0u;
    if (k >= n) return false;
    if (tmp[k] == '0' && (tmp[k + 1u] == 'x' || tmp[k + 1u] == 'X')) {
        k += 2u;
        if (k >= n) return false;
        for (; k < n; k++) if (!isxdigit((unsigned char)tmp[k])) return false;
    } else {
        for (; k < n; k++) if (!isdigit((unsigned char)tmp[k])) return false;
    }
    snprintf(out, out_sz, "%s", tmp);
    return true;
}

int driver_bindgen_c(int argc, const char *const *argv) {
    const char *header = NULL;
    const char *lib_name = "c";
    const char *out_path = NULL;
    for (int i = 0; i < argc; i++) {
        if (te_starts_with(argv[i], "--lib=")) lib_name = argv[i] + 6;
        else if (te_starts_with(argv[i], "--out=")) out_path = argv[i] + 6;
        else if (te_starts_with(argv[i], "-o=")) out_path = argv[i] + 3;
        else if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) { fprintf(stderr, "error[CZ072]: -o membutuhkan path\n"); return 1; }
            out_path = argv[++i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "error[CZ072]: flag bindgen-c tidak dikenal: %s\n", argv[i]);
            return 1;
        } else {
            header = argv[i];
        }
    }
    if (!header) {
        fprintf(stderr, "error[CZ072]: pemakaian: cz bindgen-c <header.h> [--lib=<nama>] [-o <out.cz>]\n");
        return 1;
    }

    size_t raw_len = 0;
    char *raw = te_read_file(header, &raw_len);
    if (!raw) {
        fprintf(stderr, "error[CZ074]: gagal membaca header '%s'\n", header);
        return 1;
    }

    StrBuf clean;
    strbuf_init(&clean);
    bg_strip_comments(raw, raw_len, &clean);
    free(raw);

    StrBuf out;
    strbuf_init(&out);
    strbuf_push_fmt(&out, "// Auto-generated by `cz bindgen-c` from %s (lib: %s)\n\n", header, lib_name);

    BgTypedef tds[64];
    size_t td_cnt = 0;
    StrBuf stmt;
    strbuf_init(&stmt);
    int brace_depth = 0;

    size_t i = 0;
    while (i < clean.len) {
        char c = clean.data[i];
        if (c == '#') {
            size_t ls = i;
            while (i < clean.len && clean.data[i] != '\n') i++;
            size_t le = i;
            if (i < clean.len) i++;
            size_t ln = le - ls;
            if (ln > 8u && memcmp(clean.data + ls, "#define ", 8u) == 0 && brace_depth == 0) {
                char line[512];
                size_t cl = ln - 8u < sizeof(line) - 1u ? ln - 8u : sizeof(line) - 1u;
                memcpy(line, clean.data + ls + 8u, cl);
                line[cl] = '\0';
                bg_trim(line);
                size_t k = 0;
                while (line[k] && bg_is_ident_char(line[k])) k++;
                if (k > 0 && (line[k] == ' ' || line[k] == '\t')) {
                    line[k] = '\0';
                    char val_lit[64];
                    if (bg_parse_int_define(line + k + 1u, val_lit, sizeof(val_lit))) {
                        strbuf_push_fmt(&out, "const %s: i64 = %s\n", line, val_lit);
                    }
                }
            }
            continue;
        }
        if (c == '{') { brace_depth++; strbuf_clear(&stmt); i++; continue; }
        if (c == '}') { if (brace_depth > 0) brace_depth--; strbuf_clear(&stmt); i++; continue; }
        if (brace_depth > 0) { i++; continue; }
        if (c == ';') {
            if (stmt.len > 0) {
                char *s = stmt.data;
                bg_trim(s);
                if (te_starts_with(s, "typedef ") && !strchr(s, '(') && td_cnt < 64u) {
                    char *sp = strrchr(s, ' ');
                    if (sp && sp[1]) {
                        char cz[64];
                        *sp = '\0';
                        bg_map_type(s + 8, tds, td_cnt, cz, sizeof(cz));
                        snprintf(tds[td_cnt].alias, sizeof(tds[td_cnt].alias), "%s", sp + 1);
                        snprintf(tds[td_cnt].cz_type, sizeof(tds[td_cnt].cz_type), "%s", cz);
                        td_cnt++;
                    }
                } else if (!te_starts_with(s, "typedef ") && !te_starts_with(s, "static ") &&
                           !te_starts_with(s, "inline ") && strchr(s, '(') && strchr(s, ')')) {
                    if (te_starts_with(s, "extern ")) { memmove(s, s + 7, strlen(s + 7) + 1u); bg_trim(s); }
                    char *lp = strchr(s, '(');
                    char *rp = strrchr(s, ')');
                    if (lp && rp && rp > lp && !strstr(lp, "...")) {
                        *lp = '\0';
                        *rp = '\0';
                        char *ne = lp;
                        while (ne > s && isspace((unsigned char)ne[-1])) ne--;
                        *ne = '\0';
                        char *ns = ne;
                        while (ns > s && bg_is_ident_char(ns[-1])) ns--;
                        if (ns > s && ns[0] != '\0') {
                            char fn_name[128];
                            snprintf(fn_name, sizeof(fn_name), "%s", ns);
                            *ns = '\0';
                            char ret_cz[64];
                            bg_map_type(s, tds, td_cnt, ret_cz, sizeof(ret_cz));

                            strbuf_push_fmt(&out, "extern \"%s\" fn %s(", lib_name, fn_name);
                            char *args = lp + 1;
                            bg_trim(args);
                            int pidx = 0;
                            if (args[0] != '\0' && strcmp(args, "void") != 0) {
                                char *cur = args;
                                while (cur && *cur) {
                                    char *comma = strchr(cur, ',');
                                    if (comma) *comma = '\0';
                                    bg_trim(cur);
                                    if (cur[0]) {
                                        /* Split trailing param name from C type. */
                                        size_t al = strlen(cur);
                                        char pname[64];
                                        char ptype_raw[128];
                                        size_t pe = al;
                                        while (pe > 0 && isspace((unsigned char)cur[pe - 1u])) pe--;
                                        size_t ps = pe;
                                        while (ps > 0 && bg_is_ident_char(cur[ps - 1u])) ps--;
                                        bool has_name = (ps > 0 && ps < pe && cur[ps - 1u] != ' ' ? false : (ps > 0 && ps < pe));
                                        if (ps > 0 && cur[ps - 1u] == '*') has_name = true;
                                        if (has_name) {
                                            size_t nl = pe - ps;
                                            if (nl >= sizeof(pname)) nl = sizeof(pname) - 1u;
                                            memcpy(pname, cur + ps, nl);
                                            pname[nl] = '\0';
                                            size_t tl = ps < sizeof(ptype_raw) - 1u ? ps : sizeof(ptype_raw) - 1u;
                                            memcpy(ptype_raw, cur, tl);
                                            ptype_raw[tl] = '\0';
                                        } else {
                                            snprintf(pname, sizeof(pname), "p%d", pidx);
                                            snprintf(ptype_raw, sizeof(ptype_raw), "%s", cur);
                                        }
                                        if (strcmp(pname, "type") == 0 || strcmp(pname, "in") == 0 ||
                                            strcmp(pname, "fn") == 0 || strcmp(pname, "match") == 0 ||
                                            strcmp(pname, "use") == 0 || strcmp(pname, "as") == 0 ||
                                            strcmp(pname, "var") == 0 || strcmp(pname, "let") == 0) {
                                            snprintf(pname, sizeof(pname), "p%d", pidx);
                                        }
                                        char pcz[64];
                                        bg_map_type(ptype_raw, tds, td_cnt, pcz, sizeof(pcz));
                                        if (pidx > 0) strbuf_push_cstr(&out, ", ");
                                        strbuf_push_fmt(&out, "%s: %s", pname, pcz);
                                        pidx++;
                                    }
                                    cur = comma ? (comma + 1) : NULL;
                                }
                            }
                            strbuf_push_fmt(&out, ") -> %s\n", ret_cz);
                        }
                    } else if (lp && strstr(lp, "...")) {
                        strbuf_push_fmt(&out, "// skipped variadic prototype: %s\n", s);
                    }
                }
            }
            strbuf_clear(&stmt);
            i++;
            continue;
        }
        strbuf_push_char(&stmt, (c == '\n' || c == '\r' || c == '\t') ? ' ' : c);
        i++;
    }

    strbuf_destroy(&stmt);
    strbuf_destroy(&clean);
    bool ok = te_write_output(out_path, &out);
    strbuf_destroy(&out);
    return ok ? 0 : 1;
}

static bool te_mkdir_p(const char *path) {
    char buf[1024];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return false;
    memcpy(buf, path, len + 1u);
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '/' || buf[i] == '\\') {
            char saved = buf[i];
            if (i > 0 && buf[i - 1] != ':') {
                buf[i] = '\0';
#ifdef _WIN32
                CreateDirectoryA(buf, NULL);
#else
                mkdir(buf, 0755);
#endif
                buf[i] = saved;
            }
        }
    }
#ifdef _WIN32
    CreateDirectoryA(buf, NULL);
#else
    mkdir(buf, 0755);
#endif
    return true;
}

int driver_emit_android_host(int argc, const char *const *argv) {
    const char *out_dir = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) { out_dir = argv[++i]; }
        else if (strncmp(argv[i], "--out=", 6) == 0) { out_dir = argv[i] + 6; }
        else if (argv[i][0] != '-') { out_dir = argv[i]; }
        else {
            fprintf(stderr, "error[CZ072]: flag emit-android-host tidak dikenal: %s\n", argv[i]);
            return 1;
        }
    }
    if (!out_dir || !out_dir[0]) {
        fprintf(stderr, "error[CZ072]: pemakaian: cz emit-android-host -o <dir>\n");
        return 1;
    }
    size_t n = sizeof(CZ_EMBEDDED_ANDROID_HOST) / sizeof(CZ_EMBEDDED_ANDROID_HOST[0]);
    for (size_t i = 0; i < n; i++) {
        const EmbeddedHostFile *hf = &CZ_EMBEDDED_ANDROID_HOST[i];
        char full[1024];
        int w = snprintf(full, sizeof(full), "%s/%s", out_dir, hf->rel_path);
        if (w <= 0 || (size_t)w >= sizeof(full)) return 1;
        char dirbuf[1024];
        memcpy(dirbuf, full, (size_t)w + 1u);
        char *sl = strrchr(dirbuf, '/');
        if (sl) { *sl = '\0'; te_mkdir_p(dirbuf); }
        FILE *fp = fopen(full, "wb");
        if (!fp) {
            fprintf(stderr, "error[CZ074]: gagal menulis '%s'\n", full);
            return 1;
        }
        for (size_t p = 0; p < hf->part_count; p++) {
            if (hf->part_lens[p] > 0 && fwrite(hf->parts[p], 1, hf->part_lens[p], fp) != hf->part_lens[p]) {
                fclose(fp);
                return 1;
            }
        }
        if (fclose(fp) != 0) return 1;
    }
    return 0;
}
