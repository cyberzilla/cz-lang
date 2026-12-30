#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "pkg.h"

#include "../common/str.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <direct.h>
#define pkg_mkdir(p) _mkdir(p)
#define pkg_close_sock(s) closesocket((SOCKET)(s))
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#define pkg_mkdir(p) mkdir((p), 0755)
#define pkg_close_sock(s) close((int)(s))
#endif

/* ============================= PURE C11 SHA-256 (FIPS 180-4) ============================= */

static const uint32_t SHA256_K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static void sha256_block(uint32_t h[8], const uint8_t b[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)b[i * 4] << 24) | ((uint32_t)b[i * 4 + 1] << 16) |
               ((uint32_t)b[i * 4 + 2] << 8) | (uint32_t)b[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], bv = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hv = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = hv + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & bv) ^ (a & c) ^ (bv & c);
        uint32_t t2 = S0 + maj;
        hv = g; g = f; f = e; e = d + t1; d = c; c = bv; bv = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bv; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hv;
}

void cz_sha256(const uint8_t *data, size_t len, uint8_t out_hash[32]) {
    uint32_t h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    uint8_t blk[64];
    size_t pos = 0;
    while (pos + 64u <= len) {
        sha256_block(h, data + pos);
        pos += 64u;
    }
    size_t rem = len - pos;
    memset(blk, 0, sizeof(blk));
    if (rem > 0 && data) memcpy(blk, data + pos, rem);
    blk[rem] = 0x80u;
    if (rem > 55u) {
        sha256_block(h, blk);
        memset(blk, 0, sizeof(blk));
    }
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) blk[63 - i] = (uint8_t)(bit_len >> (i * 8));
    sha256_block(h, blk);
    for (int i = 0; i < 8; i++) {
        out_hash[i * 4 + 0] = (uint8_t)(h[i] >> 24);
        out_hash[i * 4 + 1] = (uint8_t)(h[i] >> 16);
        out_hash[i * 4 + 2] = (uint8_t)(h[i] >> 8);
        out_hash[i * 4 + 3] = (uint8_t)(h[i]);
    }
}

void cz_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
    static const char HEX[] = "0123456789abcdef";
    uint8_t digest[32];
    cz_sha256(data, len, digest);
    for (int i = 0; i < 32; i++) {
        out_hex[i * 2]     = HEX[digest[i] >> 4];
        out_hex[i * 2 + 1] = HEX[digest[i] & 0x0Fu];
    }
    out_hex[64] = '\0';
}

/* ============================= cz.toml / cz.lock PACKAGE MANAGER ============================= */

typedef struct PkgDep {
    char name[64];
    char path[260];
} PkgDep;

static char *pkg_read_file(const char *path, size_t *out_len) {
    if (!path || path[0] == '\0') return NULL;
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) return NULL;
#else
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;
#endif
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || sz > 64L * 1024L * 1024L) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(f); return NULL; }
    size_t n = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[n] = '\0';
    if (out_len) *out_len = n;
    return buf;
}

static bool pkg_write_file(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = (len == 0) || (fwrite(data, 1, len, f) == len);
    if (fclose(f) != 0) ok = false;
    return ok;
}

static bool pkg_hash_entry(const char *dep_path, char out_hex[65]) {
    size_t len = 0;
    char *buf = pkg_read_file(dep_path, &len);
    if (!buf) {
        char cand[320];
        snprintf(cand, sizeof(cand), "%s/cz.toml", dep_path);
        buf = pkg_read_file(cand, &len);
        if (!buf) {
            snprintf(cand, sizeof(cand), "%s/main.cz", dep_path);
            buf = pkg_read_file(cand, &len);
        }
    }
    if (!buf) return false;
    cz_sha256_hex((const uint8_t *)buf, len, out_hex);
    free(buf);
    return true;
}

static void trim_ws(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
    size_t st = 0;
    while (s[st] == ' ' || s[st] == '\t') st++;
    if (st > 0) memmove(s, s + st, strlen(s + st) + 1u);
}

static int pkg_parse_deps(const char *toml_path, PkgDep *deps, int max_deps) {
    size_t len = 0;
    char *raw = pkg_read_file(toml_path, &len);
    if (!raw) return -1;
    int count = 0;
    bool in_deps = false;
    char *p = raw;
    while (*p) {
        char line[512];
        size_t li = 0;
        while (*p && *p != '\n' && li + 1u < sizeof(line)) line[li++] = *p++;
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
        line[li] = '\0';
        trim_ws(line);
        if (line[0] == '\0' || line[0] == '#') continue;
        if (line[0] == '[') { in_deps = (strcmp(line, "[dependencies]") == 0); continue; }
        if (!in_deps || count >= max_deps) continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char key[64];
        size_t kl = strlen(line);
        if (kl >= sizeof(key)) kl = sizeof(key) - 1u;
        memcpy(key, line, kl);
        key[kl] = '\0';
        trim_ws(key);
        char *q1 = strchr(eq + 1, '"');
        if (!q1) continue;
        char *q2 = strchr(q1 + 1, '"');
        if (!q2) continue;
        *q2 = '\0';
        snprintf(deps[count].name, sizeof(deps[count].name), "%s", key);
        snprintf(deps[count].path, sizeof(deps[count].path), "%s", q1 + 1);
        count++;
    }
    free(raw);
    return count;
}

static bool pkg_has_deps_section(const char *raw) {
    return strstr(raw, "[dependencies]") != NULL;
}

static bool pkg_is_safe_name(const char *s) {
    if (!s || s[0] == '\0') return false;
    size_t n = strlen(s);
    if (n > 63u) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

static bool pkg_is_safe_rel_path(const char *s) {
    if (!s || s[0] == '\0' || s[0] == '/' || s[0] == '\\') return false;
    size_t n = strlen(s);
    if (n >= 260u) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c == '\\' || c == ':') return false;
    }
    const char *p = s;
    while (*p) {
        const char *sl = strchr(p, '/');
        size_t slen = sl ? (size_t)(sl - p) : strlen(p);
        if (slen == 0 || (slen == 2u && p[0] == '.' && p[1] == '.')) return false;
        if (!sl) break;
        p = sl + 1;
    }
    return true;
}

static bool pkg_upsert_dep(const char *manifest, const char *name, const char *path_val) {
    size_t mlen = 0;
    char *mraw = pkg_read_file(manifest, &mlen);
    if (!mraw) return false;
    StrBuf sb;
    strbuf_init(&sb);
    bool in_deps = false;
    bool replaced = false;
    bool saw_deps = false;
    const char *p = mraw;
    while (*p) {
        const char *ls = p;
        while (*p && *p != '\n') p++;
        size_t raw_len = (size_t)(p - ls);
        if (*p == '\n') p++;
        char line[512];
        size_t cl = raw_len < sizeof(line) - 1u ? raw_len : sizeof(line) - 1u;
        memcpy(line, ls, cl);
        line[cl] = '\0';
        trim_ws(line);
        if (line[0] == '[') {
            if (in_deps && !replaced) {
                strbuf_push_fmt(&sb, "%s = \"%s\"\n", name, path_val);
                replaced = true;
            }
            in_deps = (strcmp(line, "[dependencies]") == 0);
            if (in_deps) saw_deps = true;
            strbuf_push_bytes(&sb, ls, raw_len);
            strbuf_push_char(&sb, '\n');
            continue;
        }
        if (in_deps && line[0] != '\0' && line[0] != '#') {
            char *eq = strchr(line, '=');
            if (eq) {
                *eq = '\0';
                trim_ws(line);
                if (strcmp(line, name) == 0) {
                    if (!replaced) {
                        strbuf_push_fmt(&sb, "%s = \"%s\"\n", name, path_val);
                        replaced = true;
                    }
                    continue;
                }
            }
        }
        strbuf_push_bytes(&sb, ls, raw_len);
        strbuf_push_char(&sb, '\n');
    }
    if (!replaced) {
        if (!saw_deps && !pkg_has_deps_section(mraw)) {
            if (sb.len > 0 && sb.data[sb.len - 1] != '\n') strbuf_push_char(&sb, '\n');
            strbuf_push_cstr(&sb, "\n[dependencies]\n");
        }
        strbuf_push_fmt(&sb, "%s = \"%s\"\n", name, path_val);
    }
    bool ok = pkg_write_file(manifest, sb.data ? sb.data : "", sb.len);
    strbuf_destroy(&sb);
    free(mraw);
    return ok;
}

static bool pkg_status_is_200(const char *resp, size_t len) {
    if (len < 12u || strncmp(resp, "HTTP/1.", 7) != 0) return false;
    const char *sp = strchr(resp, ' ');
    if (!sp || (size_t)(sp - resp) + 4u > len) return false;
    while (*sp == ' ') sp++;
    return sp[0] == '2' && sp[1] == '0' && sp[2] == '0' &&
           (sp[3] == ' ' || sp[3] == '\r' || sp[3] == '\n');
}

static bool pkg_is_chunked_hdr(const char *hdr, size_t hlen) {
    const char *p = hdr;
    const char *end = hdr + hlen;
    while (p + 18u < end) {
        if ((p == hdr || p[-1] == '\n') &&
            (p[0] == 'T' || p[0] == 't') && (p[1] == 'r' || p[1] == 'R') &&
            (p[2] == 'a' || p[2] == 'A') && (p[3] == 'n' || p[3] == 'N')) {
            char line[256];
            size_t li = 0;
            while (p + li < end && p[li] != '\r' && p[li] != '\n' && li + 1u < sizeof(line)) {
                char ch = p[li];
                line[li] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch;
                li++;
            }
            line[li] = '\0';
            if (strncmp(line, "transfer-encoding:", 18) == 0 && strstr(line + 18, "chunked") != NULL) {
                return true;
            }
        }
        p++;
    }
    return false;
}

static char *pkg_decode_chunked_body(const char *raw, size_t rlen, size_t *out_len) {
    StrBuf out;
    strbuf_init(&out);
    size_t p = 0;
    while (p < rlen) {
        size_t csz = 0;
        size_t digits = 0;
        while (p < rlen && raw[p] != '\r' && raw[p] != '\n' && raw[p] != ';') {
            char c = raw[p++];
            size_t v = 0;
            if (c >= '0' && c <= '9') v = (size_t)(c - '0');
            else if (c >= 'a' && c <= 'f') v = (size_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v = (size_t)(c - 'A' + 10);
            else { strbuf_destroy(&out); return NULL; }
            if (csz > ((size_t)-1 >> 4)) { strbuf_destroy(&out); return NULL; }
            csz = (csz << 4) | v;
            digits++;
        }
        if (digits == 0) { strbuf_destroy(&out); return NULL; }
        while (p < rlen && raw[p] != '\n') p++;
        if (p >= rlen) { strbuf_destroy(&out); return NULL; }
        p++;
        if (csz == 0) {
            char *res = (char *)malloc(out.len + 1u);
            if (!res) { strbuf_destroy(&out); return NULL; }
            if (out.len > 0) memcpy(res, out.data, out.len);
            res[out.len] = '\0';
            if (out_len) *out_len = out.len;
            strbuf_destroy(&out);
            return res;
        }
        if (csz > rlen - p) { strbuf_destroy(&out); return NULL; }
        strbuf_push_bytes(&out, raw + p, csz);
        p += csz;
        if (p + 1u < rlen && raw[p] == '\r' && raw[p + 1u] == '\n') p += 2u;
        else if (p < rlen && raw[p] == '\n') p += 1u;
        else { strbuf_destroy(&out); return NULL; }
    }
    strbuf_destroy(&out);
    return NULL;
}

static bool pkg_is_safe_url(const char *s, bool allow_local_dir) {
    if (!s || s[0] == '\0' || s[0] == '-') return false;
    size_t n = strlen(s);
    if (n > 512u) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 0x20u || c == 0x7Fu || c == '"' || c == '\'' || c == '`' || c == ';') return false;
    }
    if (strncmp(s, "https://", 8) == 0 || strncmp(s, "http://", 7) == 0 ||
        strncmp(s, "file://", 7) == 0 || strncmp(s, "git://", 6) == 0) {
        return true;
    }
    if (allow_local_dir) {
        if (s[0] == '/' || (n >= 2u && s[0] == '.' && (s[1] == '/' || s[1] == '\\')) ||
            (n >= 3u && s[0] == '.' && s[1] == '.' && (s[2] == '/' || s[2] == '\\')) ||
            (n >= 3u && ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')) && s[1] == ':' && (s[2] == '/' || s[2] == '\\'))) {
            return true;
        }
    }
    return false;
}

static bool pkg_is_safe_ref(const char *s) {
    if (!s || s[0] == '\0' || s[0] == '-') return false;
    size_t n = strlen(s);
    if (n > 127u) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == '/';
        if (!ok) return false;
        if (c == '.' && i + 1u < n && s[i + 1u] == '.') return false;
    }
    return true;
}

/* Zero-shell subprocess runner (CreateProcessA / fork+execvp). Optionally redirects stdout to capture_path. */
static int pkg_run_argv(const char *const *argv, const char *capture_path) {
    if (!argv || !argv[0]) return -1;
#ifdef _WIN32
    StrBuf cmd;
    strbuf_init(&cmd);
    for (int i = 0; argv[i] != NULL; i++) {
        if (i > 0) strbuf_push_char(&cmd, ' ');
        const char *a = argv[i];
        bool need_q = (a[0] == '\0');
        for (const char *p = a; *p; p++) {
            if (*p == ' ' || *p == '\t' || *p == '"') { need_q = true; break; }
        }
        if (!need_q) {
            strbuf_push_cstr(&cmd, a);
        } else {
            strbuf_push_char(&cmd, '"');
            size_t bs = 0;
            for (const char *p = a; *p; p++) {
                if (*p == '\\') { bs++; }
                else if (*p == '"') {
                    for (size_t k = 0; k < bs * 2u + 1u; k++) strbuf_push_char(&cmd, '\\');
                    strbuf_push_char(&cmd, '"');
                    bs = 0;
                } else {
                    for (size_t k = 0; k < bs; k++) strbuf_push_char(&cmd, '\\');
                    bs = 0;
                    strbuf_push_char(&cmd, *p);
                }
            }
            for (size_t k = 0; k < bs * 2u; k++) strbuf_push_char(&cmd, '\\');
            strbuf_push_char(&cmd, '"');
        }
    }
    strbuf_push_char(&cmd, '\0');
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    HANDLE out_h = INVALID_HANDLE_VALUE;
    BOOL inherit = FALSE;
    if (capture_path) {
        SECURITY_ATTRIBUTES sa;
        memset(&sa, 0, sizeof(sa));
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        out_h = CreateFileA(capture_path, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (out_h == INVALID_HANDLE_VALUE) { strbuf_destroy(&cmd); return -1; }
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = out_h;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        inherit = TRUE;
    }
    BOOL ok = CreateProcessA(NULL, cmd.data, NULL, NULL, inherit, 0, NULL, NULL, &si, &pi);
    strbuf_destroy(&cmd);
    if (!ok) {
        if (out_h != INVALID_HANDLE_VALUE) CloseHandle(out_h);
        return -1;
    }
    WaitForSingleObject(pi.hProcess, 120000u);
    DWORD code = 1;
    if (!GetExitCodeProcess(pi.hProcess, &code)) code = 1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (out_h != INVALID_HANDLE_VALUE) CloseHandle(out_h);
    return (int)code;
#else
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (capture_path) {
            int fd = open(capture_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0) _exit(126);
            if (dup2(fd, STDOUT_FILENO) < 0) { close(fd); _exit(126); }
            close(fd);
        }
        execvp(argv[0], (char *const *)(uintptr_t)argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
#endif
}

static bool pkg_read_git_meta(const char *dep_path, char out_meta[600]) {
    char mpath[360];
    snprintf(mpath, sizeof(mpath), "%s/.cz_git", dep_path);
    size_t n = 0;
    char *raw = pkg_read_file(mpath, &n);
    if (!raw) return false;
    trim_ws(raw);
    if (raw[0] == '\0') { free(raw); return false; }
    snprintf(out_meta, 600u, "%s", raw);
    free(raw);
    return true;
}

static bool pkg_dir_exists(const char *path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static bool pkg_mkdir_p(const char *path) {
    char tmp[320];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) return false;
    memcpy(tmp, path, n + 1u);
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            char old = tmp[i];
            tmp[i] = '\0';
            if (tmp[0] != '\0' && !(i == 2u && tmp[1] == ':')) (void)pkg_mkdir(tmp);
            tmp[i] = old;
        }
    }
    (void)pkg_mkdir(tmp);
    return pkg_dir_exists(path);
}

static char *pkg_https_get(const char *url, size_t *out_len) {
    if (!pkg_is_safe_url(url, false)) return NULL;
#ifdef _WIN32
    char tmp_path[MAX_PATH];
    DWORD tn = GetTempPathA(sizeof(tmp_path), tmp_path);
    if (tn == 0 || tn + 32u >= sizeof(tmp_path)) return NULL;
    char out_file[MAX_PATH];
    snprintf(out_file, sizeof(out_file), "%scz_pkg_dl_%lu.tmp", tmp_path, (unsigned long)GetCurrentProcessId());
    const char *curl_bin = "curl.exe";
#else
    char out_file[128];
    snprintf(out_file, sizeof(out_file), "/tmp/cz_pkg_dl_%ld.tmp", (long)getpid());
    const char *curl_bin = "curl";
#endif
    const char *argv[] = { curl_bin, "-fsSL", "--max-time", "20", "-o", out_file, url, NULL };
    int rc = pkg_run_argv(argv, NULL);
    if (rc != 0) { (void)remove(out_file); return NULL; }
    char *data = pkg_read_file(out_file, out_len);
    (void)remove(out_file);
    return data;
}

static char *pkg_http_get(const char *url, size_t *out_len) {
    if (strncmp(url, "http://", 7) != 0) return NULL;
    const char *hp = url + 7;
    const char *sl = strchr(hp, '/');
    char host_port[256];
    const char *path = sl ? sl : "/";
    size_t hplen = sl ? (size_t)(sl - hp) : strlen(hp);
    if (hplen == 0 || hplen >= sizeof(host_port)) return NULL;
    memcpy(host_port, hp, hplen);
    host_port[hplen] = '\0';
    char host[256];
    int port = 80;
    if (host_port[0] == '[') {
        char *rb = strchr(host_port, ']');
        if (!rb) return NULL;
        *rb = '\0';
        size_t hl = strlen(host_port + 1);
        if (hl == 0 || hl >= sizeof(host)) return NULL;
        memcpy(host, host_port + 1, hl + 1u);
        if (rb[1] == ':') {
            if (!cz_parse_int_checked(rb + 2, &port) || port <= 0 || port > 65535) return NULL;
        } else if (rb[1] != '\0') {
            return NULL;
        }
    } else {
        char *col = strchr(host_port, ':');
        if (col) {
            *col = '\0';
            if (!cz_parse_int_checked(col + 1, &port) || port <= 0 || port > 65535) return NULL;
        }
        if (strlen(host_port) >= sizeof(host)) return NULL;
        memcpy(host, host_port, strlen(host_port) + 1u);
    }
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return NULL;
    SOCKET s = INVALID_SOCKET;
#else
    int s = -1;
#endif
    struct addrinfo hints, *res = NULL, *ai = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
#ifdef _WIN32
        WSACleanup();
#endif
        return NULL;
    }
    bool connected = false;
    for (ai = res; ai != NULL; ai = ai->ai_next) {
#ifdef _WIN32
        s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
#else
        s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s < 0) continue;
#endif
        if (connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0) {
            connected = true;
            break;
        }
        pkg_close_sock(s);
#ifdef _WIN32
        s = INVALID_SOCKET;
#else
        s = -1;
#endif
    }
    freeaddrinfo(res);
    if (!connected) {
#ifdef _WIN32
        WSACleanup();
#endif
        return NULL;
    }
#ifdef _WIN32
    DWORD tv_ms = 10000u;
    (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv_ms, sizeof(tv_ms));
    (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv_ms, sizeof(tv_ms));
#else
    struct timeval tv;
    tv.tv_sec = 10;
    tv.tv_usec = 0;
    (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    char req[512];
    int rlen = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req) || send(s, req, (int)rlen, 0) != rlen) {
        pkg_close_sock(s);
#ifdef _WIN32
        WSACleanup();
#endif
        return NULL;
    }
    StrBuf resp;
    strbuf_init(&resp);
    char chunk[1024];
    for (;;) {
        int n = recv(s, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        strbuf_push_bytes(&resp, chunk, (size_t)n);
    }
    pkg_close_sock(s);
#ifdef _WIN32
    WSACleanup();
#endif
    if (!resp.data || !pkg_status_is_200(resp.data, resp.len)) {
        strbuf_destroy(&resp);
        return NULL;
    }
    const char *sep = strstr(resp.data, "\r\n\r\n");
    if (!sep) { strbuf_destroy(&resp); return NULL; }
    size_t hlen = (size_t)(sep - resp.data) + 2u;
    const char *braw = sep + 4;
    size_t blen = resp.len - (size_t)(braw - resp.data);
    char *body = NULL;
    size_t final_len = 0;
    if (pkg_is_chunked_hdr(resp.data, hlen)) {
        body = pkg_decode_chunked_body(braw, blen, &final_len);
    } else {
        body = (char *)malloc(blen + 1u);
        if (body) {
            if (blen > 0) memcpy(body, braw, blen);
            body[blen] = '\0';
            final_len = blen;
        }
    }
    strbuf_destroy(&resp);
    if (!body) return NULL;
    if (out_len) *out_len = final_len;
    return body;
}

static char *pkg_reg_read(const char *reg, const char *rel, size_t *out_len) {
    char url[512];
    size_t rl = strlen(reg);
    while (rl > 0 && reg[rl - 1] == '/') rl--;
    snprintf(url, sizeof(url), "%.*s/%s", (int)rl, reg, rel);
    if (strncmp(url, "https://", 8) == 0) return pkg_https_get(url, out_len);
    if (strncmp(url, "http://", 7) == 0) return pkg_http_get(url, out_len);
    return pkg_read_file(url, out_len);
}

static bool pkg_semver_parse(const char *s, int *maj, int *min, int *pat) {
    char *e = NULL;
    long a = strtol(s, &e, 10);
    if (!e || e == s || a < 0 || a > 999999) return false;
    long b = 0, c = 0;
    if (*e == '.') {
        const char *p2 = e + 1;
        b = strtol(p2, &e, 10);
        if (!e || e == p2 || b < 0 || b > 999999) return false;
        if (*e == '.') {
            const char *p3 = e + 1;
            c = strtol(p3, &e, 10);
            if (!e || e == p3 || c < 0 || c > 999999) return false;
        }
    }
    *maj = (int)a; *min = (int)b; *pat = (int)c;
    return true;
}

static int pkg_semver_cmp(int a0, int a1, int a2, int b0, int b1, int b2) {
    if (a0 != b0) return (a0 < b0) ? -1 : 1;
    if (a1 != b1) return (a1 < b1) ? -1 : 1;
    if (a2 != b2) return (a2 < b2) ? -1 : 1;
    return 0;
}

static bool pkg_semver_match(const char *ver, const char *constraint) {
    if (!constraint || constraint[0] == '\0' || strcmp(constraint, "*") == 0) return true;
    int v0 = 0, v1 = 0, v2 = 0, c0 = 0, c1 = 0, c2 = 0;
    if (!pkg_semver_parse(ver, &v0, &v1, &v2)) return false;
    if (constraint[0] == '^') {
        if (!pkg_semver_parse(constraint + 1, &c0, &c1, &c2)) return false;
        if (c0 > 0) return v0 == c0 && pkg_semver_cmp(v0, v1, v2, c0, c1, c2) >= 0;
        return v0 == 0 && v1 == c1 && v2 >= c2;
    }
    if (constraint[0] == '~') {
        if (!pkg_semver_parse(constraint + 1, &c0, &c1, &c2)) return false;
        return v0 == c0 && v1 == c1 && v2 >= c2;
    }
    if (strncmp(constraint, ">=", 2) == 0) {
        if (!pkg_semver_parse(constraint + 2, &c0, &c1, &c2)) return false;
        return pkg_semver_cmp(v0, v1, v2, c0, c1, c2) >= 0;
    }
    if (constraint[0] == '=') {
        if (!pkg_semver_parse(constraint + 1, &c0, &c1, &c2)) return false;
        return pkg_semver_cmp(v0, v1, v2, c0, c1, c2) == 0;
    }
    if (!pkg_semver_parse(constraint, &c0, &c1, &c2)) return false;
    return pkg_semver_cmp(v0, v1, v2, c0, c1, c2) == 0;
}

int driver_pkg(int argc, const char *const *argv) {
    if (argc < 1) {
        puts("Pemakaian: cz pkg <list|add <nama> <path>|add <nama> --git=<url> [--ref=<ref>]|fetch <nama> --registry=<url_atau_dir> [--version=<semver>]|publish <nama> <ver> <file.cz> --registry=<dir>|lock|verify> [--manifest=cz.toml]");
        return 1;
    }
    const char *sub = argv[0];
    const char *manifest = "cz.toml";
    const char *lock_path = "cz.lock";
    const char *registry = NULL;
    const char *git_url = NULL;
    const char *git_ref = NULL;
    const char *ver_req = NULL;
    const char *cache_dir = ".cz_cache";
    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], "--manifest=", 11) == 0) manifest = argv[i] + 11;
        else if (strncmp(argv[i], "--lock=", 7) == 0) lock_path = argv[i] + 7;
        else if (strncmp(argv[i], "--registry=", 11) == 0) registry = argv[i] + 11;
        else if (strncmp(argv[i], "--git=", 6) == 0) git_url = argv[i] + 6;
        else if (strncmp(argv[i], "--ref=", 6) == 0) git_ref = argv[i] + 6;
        else if (strncmp(argv[i], "--version=", 10) == 0) ver_req = argv[i] + 10;
        else if (strncmp(argv[i], "--cache=", 8) == 0) cache_dir = argv[i] + 8;
    }

    if (strcmp(sub, "publish") == 0) {
        if (argc < 4 || !registry) {
            fprintf(stderr, "error[CZ072]: pemakaian: cz pkg publish <nama> <ver> <file.cz> --registry=<dir>\n");
            return 1;
        }
        const char *name = argv[1], *ver = argv[2], *src_file = argv[3];
        int vm0 = 0, vm1 = 0, vm2 = 0;
        if (!pkg_is_safe_name(name) || !pkg_semver_parse(ver, &vm0, &vm1, &vm2)) {
            fprintf(stderr, "error[CZ070]: nama/versi paket tidak valid: %s@%s\n", name, ver);
            return 1;
        }
        size_t slen = 0;
        char *payload = pkg_read_file(src_file, &slen);
        if (!payload) {
            fprintf(stderr, "error[CZ070]: gagal membaca file sumber: %s\n", src_file);
            return 1;
        }
        char sha[65];
        cz_sha256_hex((const uint8_t *)payload, slen, sha);
        char pkgs_dir[320], rel_path[192], dst_path[384], idx_path[384];
        snprintf(pkgs_dir, sizeof(pkgs_dir), "%s/packages", registry);
        snprintf(rel_path, sizeof(rel_path), "packages/%s-%s.cz", name, ver);
        snprintf(dst_path, sizeof(dst_path), "%s/%s", registry, rel_path);
        snprintf(idx_path, sizeof(idx_path), "%s/index.txt", registry);
        if (!pkg_mkdir_p(pkgs_dir) || !pkg_write_file(dst_path, payload, slen)) {
            free(payload);
            fprintf(stderr, "error[CZ070]: gagal menulis paket ke registry: %s\n", dst_path);
            return 1;
        }
        free(payload);
        size_t ilen = 0;
        char *old_idx = pkg_read_file(idx_path, &ilen);
        StrBuf sb; strbuf_init(&sb);
        if (old_idx) {
            strbuf_push_bytes(&sb, old_idx, ilen);
            if (ilen > 0 && old_idx[ilen - 1u] != '\n') strbuf_push_char(&sb, '\n');
            free(old_idx);
        }
        strbuf_push_fmt(&sb, "%s|%s|%s|%s\n", name, ver, sha, rel_path);
        bool ok = pkg_write_file(idx_path, sb.data, sb.len);
        strbuf_destroy(&sb);
        if (!ok) {
            fprintf(stderr, "error[CZ070]: gagal memperbarui index.txt registry\n");
            return 1;
        }
        printf("PKG_PUBLISHED:%s@%s sha256=%s path=%s\n", name, ver, sha, rel_path);
        return 0;
    }

    if (strcmp(sub, "fetch") == 0) {
        if (argc < 2 || !registry) {
            fprintf(stderr, "error[CZ072]: pemakaian: cz pkg fetch <nama> --registry=<url_atau_dir> [--version=<semver>] [--cache=.cz_cache]\n");
            return 1;
        }
        const char *want_name = argv[1];
        if (!pkg_is_safe_name(want_name)) {
            fprintf(stderr, "error[CZ070]: nama paket tidak valid: %s\n", want_name);
            return 1;
        }
        size_t ilen = 0;
        char *idx = pkg_reg_read(registry, "index.txt", &ilen);
        if (!idx) {
            fprintf(stderr, "error[CZ070]: gagal membaca index.txt dari registry: %s\n", registry);
            return 1;
        }
        char want_ver[32] = "", want_sha[65] = "", rel_path[260] = "";
        int bv0 = -1, bv1 = -1, bv2 = -1;
        bool found = false;
        char *p = idx;
        while (*p) {
            char line[512];
            size_t li = 0;
            while (*p && *p != '\n' && li + 1u < sizeof(line)) line[li++] = *p++;
            while (*p && *p != '\n') p++;
            if (*p == '\n') p++;
            line[li] = '\0';
            trim_ws(line);
            if (line[0] == '\0' || line[0] == '#') continue;
            char *b1 = strchr(line, '|');
            if (!b1) continue;
            *b1 = '\0';
            char *b2 = strchr(b1 + 1, '|');
            if (!b2) continue;
            *b2 = '\0';
            char *b3 = strchr(b2 + 1, '|');
            if (!b3) continue;
            *b3 = '\0';
            if (strcmp(line, want_name) == 0 && pkg_semver_match(b1 + 1, ver_req)) {
                int cv0 = 0, cv1 = 0, cv2 = 0;
                bool okv = pkg_semver_parse(b1 + 1, &cv0, &cv1, &cv2);
                if (!found || (okv && pkg_semver_cmp(cv0, cv1, cv2, bv0, bv1, bv2) > 0)) {
                    snprintf(want_ver, sizeof(want_ver), "%s", b1 + 1);
                    snprintf(want_sha, sizeof(want_sha), "%s", b2 + 1);
                    snprintf(rel_path, sizeof(rel_path), "%s", b3 + 1);
                    bv0 = cv0; bv1 = cv1; bv2 = cv2;
                    found = true;
                }
            }
        }
        free(idx);
        if (!found) {
            fprintf(stderr, "error[CZ070]: paket '%s' tidak ada di registry\n", want_name);
            return 1;
        }
        if (!pkg_is_safe_rel_path(rel_path)) {
            fprintf(stderr, "error[CZ070]: path relatif paket tidak aman: %s\n", rel_path);
            return 1;
        }
        size_t plen = 0;
        char *payload = pkg_reg_read(registry, rel_path, &plen);
        if (!payload) {
            fprintf(stderr, "error[CZ070]: gagal mengunduh paket '%s' (%s)\n", want_name, rel_path);
            return 1;
        }
        char got_sha[65];
        cz_sha256_hex((const uint8_t *)payload, plen, got_sha);
        if (strcmp(got_sha, want_sha) != 0) {
            fprintf(stderr, "error[CZ070]: SHA-256 mismatch untuk '%s' (want %s, got %s)\n", want_name, want_sha, got_sha);
            free(payload);
            return 1;
        }
        (void)pkg_mkdir(cache_dir);
        char pkg_dir[320], dst_file[380];
        snprintf(pkg_dir, sizeof(pkg_dir), "%s/%s", cache_dir, want_name);
        (void)pkg_mkdir(pkg_dir);
        snprintf(dst_file, sizeof(dst_file), "%s/main.cz", pkg_dir);
        bool ok = pkg_write_file(dst_file, payload, plen);
        free(payload);
        if (!ok) {
            fprintf(stderr, "error[CZ070]: gagal menulis cache paket: %s\n", dst_file);
            return 1;
        }
        if (!pkg_upsert_dep(manifest, want_name, pkg_dir)) {
            fprintf(stderr, "error[CZ070]: gagal memperbarui manifest: %s\n", manifest);
        }
        printf("PKG_FETCHED:%s@%s sha256=%s path=%s\n", want_name, want_ver, got_sha, dst_file);
        return 0;
    }

    if (strcmp(sub, "add") == 0) {
        if (argc < 2) {
            fprintf(stderr, "error[CZ072]: pemakaian: cz pkg add <nama> (<path> | --git=<url> [--ref=<ref>])\n");
            return 1;
        }
        const char *name = argv[1];
        if (!pkg_is_safe_name(name)) {
            fprintf(stderr, "error[CZ070]: nama paket tidak valid: %s\n", name);
            return 1;
        }
        if (git_url) {
            if (!pkg_is_safe_url(git_url, true)) {
                fprintf(stderr, "error[CZ070]: URL git tidak aman: %s\n", git_url);
                return 1;
            }
            if (git_ref && !pkg_is_safe_ref(git_ref)) {
                fprintf(stderr, "error[CZ070]: ref git tidak aman: %s\n", git_ref);
                return 1;
            }
            if (!pkg_mkdir_p(cache_dir)) {
                fprintf(stderr, "error[CZ070]: gagal membuat cache: %s\n", cache_dir);
                return 1;
            }
            char pkg_dir[320], git_dir[340];
            snprintf(pkg_dir, sizeof(pkg_dir), "%s/%s", cache_dir, name);
            snprintf(git_dir, sizeof(git_dir), "%s/.git", pkg_dir);
            int rc = 0;
            if (pkg_dir_exists(git_dir)) {
                const char *fargv[] = { "git", "-C", pkg_dir, "fetch", "--depth", "1", "origin", git_ref ? git_ref : "HEAD", NULL };
                rc = pkg_run_argv(fargv, NULL);
                if (rc == 0) {
                    const char *cargv[] = { "git", "-C", pkg_dir, "checkout", "--quiet", "FETCH_HEAD", NULL };
                    rc = pkg_run_argv(cargv, NULL);
                }
            } else {
                if (git_ref) {
                    const char *bargv[] = { "git", "clone", "--depth", "1", "--branch", git_ref, git_url, pkg_dir, NULL };
                    rc = pkg_run_argv(bargv, NULL);
                    if (rc != 0) {
                        /* Ref may be a commit SHA: clone and checkout explicitly. */
                        const char *clargv[] = { "git", "clone", "--quiet", git_url, pkg_dir, NULL };
                        rc = pkg_run_argv(clargv, NULL);
                        if (rc == 0) {
                            const char *coargv[] = { "git", "-C", pkg_dir, "checkout", "--quiet", git_ref, NULL };
                            rc = pkg_run_argv(coargv, NULL);
                        }
                    }
                } else {
                    const char *clargv[] = { "git", "clone", "--depth", "1", git_url, pkg_dir, NULL };
                    rc = pkg_run_argv(clargv, NULL);
                }
            }
            if (rc != 0) {
                fprintf(stderr, "error[CZ070]: git clone/fetch gagal untuk '%s' (%s)\n", name, git_url);
                return 1;
            }
            char sha_file[360];
            snprintf(sha_file, sizeof(sha_file), "%s/.cz_head", pkg_dir);
            const char *rargv[] = { "git", "-C", pkg_dir, "rev-parse", "HEAD", NULL };
            if (pkg_run_argv(rargv, sha_file) != 0) {
                (void)remove(sha_file);
                fprintf(stderr, "error[CZ070]: gagal membaca HEAD commit untuk '%s'\n", name);
                return 1;
            }
            size_t slen = 0;
            char *commit = pkg_read_file(sha_file, &slen);
            (void)remove(sha_file);
            if (!commit) {
                fprintf(stderr, "error[CZ070]: gagal membaca hash commit '%s'\n", name);
                return 1;
            }
            trim_ws(commit);
            char meta_path[360], meta_val[640];
            snprintf(meta_path, sizeof(meta_path), "%s/.cz_git", pkg_dir);
            snprintf(meta_val, sizeof(meta_val), "%s@%s\n", git_url, commit);
            (void)pkg_write_file(meta_path, meta_val, strlen(meta_val));
            char hash[65];
            if (!pkg_hash_entry(pkg_dir, hash)) {
                fprintf(stderr, "error[CZ070]: repositori git '%s' tidak memiliki cz.toml atau main.cz\n", name);
                free(commit);
                return 1;
            }
            if (!pkg_upsert_dep(manifest, name, pkg_dir)) {
                fprintf(stderr, "error[CZ070]: gagal memperbarui manifest: %s\n", manifest);
                free(commit);
                return 1;
            }
            printf("PKG_ADDED:%s=%s git=%s@%s sha256=%s\n", name, pkg_dir, git_url, commit, hash);
            free(commit);
            return 0;
        }
        if (argc < 3) {
            fprintf(stderr, "error[CZ072]: pemakaian: cz pkg add <nama> (<path> | --git=<url> [--ref=<ref>])\n");
            return 1;
        }
        const char *path = argv[2];
        char hash[65];
        if (!pkg_hash_entry(path, hash)) {
            fprintf(stderr, "error[CZ070]: paket lokal tidak ditemukan: %s\n", path);
            return 1;
        }
        if (!pkg_upsert_dep(manifest, name, path)) {
            fprintf(stderr, "error[CZ070]: gagal memperbarui manifest: %s\n", manifest);
            return 1;
        }
        printf("PKG_ADDED:%s=%s sha256=%s\n", name, path, hash);
        return 0;
    }

    PkgDep deps[64];
    int count = pkg_parse_deps(manifest, deps, 64);
    if (count < 0) {
        fprintf(stderr, "error[CZ070]: gagal membaca manifest: %s\n", manifest);
        return 1;
    }

    if (strcmp(sub, "list") == 0) {
        for (int i = 0; i < count; i++) {
            char hash[65];
            if (pkg_hash_entry(deps[i].path, hash)) printf("%s = \"%s\" (sha256:%s)\n", deps[i].name, deps[i].path, hash);
            else printf("%s = \"%s\" (MISSING)\n", deps[i].name, deps[i].path);
        }
        printf("PKG_COUNT:%d\n", count);
        return 0;
    }

    if (strcmp(sub, "lock") == 0) {
        StrBuf sb;
        strbuf_init(&sb);
        strbuf_push_cstr(&sb, "# Cz-lang deterministic lockfile v2\n");
        for (int i = 0; i < count; i++) {
            char hash[65];
            if (!pkg_hash_entry(deps[i].path, hash)) {
                fprintf(stderr, "error[CZ070]: dependensi '%s' tidak ditemukan: %s\n", deps[i].name, deps[i].path);
                strbuf_destroy(&sb);
                return 1;
            }
            char gmeta[600];
            if (pkg_read_git_meta(deps[i].path, gmeta)) {
                strbuf_push_fmt(&sb, "%s|%s|%s|git:%s\n", deps[i].name, deps[i].path, hash, gmeta);
            } else {
                strbuf_push_fmt(&sb, "%s|%s|%s\n", deps[i].name, deps[i].path, hash);
            }
        }
        bool ok = pkg_write_file(lock_path, sb.data ? sb.data : "", sb.len);
        strbuf_destroy(&sb);
        if (!ok) return 1;
        printf("PKG_LOCKED:%d\n", count);
        return 0;
    }

    if (strcmp(sub, "verify") == 0) {
        size_t llen = 0;
        char *lraw = pkg_read_file(lock_path, &llen);
        if (!lraw) {
            fprintf(stderr, "error[CZ070]: lockfile tidak ditemukan: %s\n", lock_path);
            return 1;
        }
        int checked = 0;
        char *p = lraw;
        while (*p) {
            char line[512];
            size_t li = 0;
            while (*p && *p != '\n' && li + 1u < sizeof(line)) line[li++] = *p++;
            while (*p && *p != '\n') p++;
            if (*p == '\n') p++;
            line[li] = '\0';
            trim_ws(line);
            if (line[0] == '\0' || line[0] == '#') continue;
            char *b1 = strchr(line, '|');
            if (!b1) continue;
            *b1 = '\0';
            char *b2 = strchr(b1 + 1, '|');
            if (!b2) continue;
            *b2 = '\0';
            char *b3 = strchr(b2 + 1, '|');
            if (b3) *b3 = '\0';
            const char *name = line, *path = b1 + 1, *want = b2 + 1;
            char got[65];
            if (!pkg_hash_entry(path, got) || strcmp(got, want) != 0) {
                fprintf(stderr, "error[CZ070]: integritas paket '%s' gagal (expected %s)\n", name, want);
                free(lraw);
                return 1;
            }
            checked++;
        }
        free(lraw);
        if (checked != count) {
            fprintf(stderr, "error[CZ070]: lockfile tidak sinkron (%d vs %d dependensi)\n", checked, count);
            return 1;
        }
        printf("PKG_VERIFY_OK:%d\n", checked);
        return 0;
    }

    fprintf(stderr, "error[CZ072]: subperintah pkg tidak dikenal: %s\n", sub);
    return 1;
}
