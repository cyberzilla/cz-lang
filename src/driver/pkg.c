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
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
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
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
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

static char *pkg_http_get(const char *url, size_t *out_len) {
    if (strncmp(url, "http://", 7) != 0) return NULL;
    const char *hp = url + 7;
    const char *sl = strchr(hp, '/');
    char host_port[128];
    const char *path = sl ? sl : "/";
    size_t hplen = sl ? (size_t)(sl - hp) : strlen(hp);
    if (hplen == 0 || hplen >= sizeof(host_port)) return NULL;
    memcpy(host_port, hp, hplen);
    host_port[hplen] = '\0';
    char host[64];
    int port = 80;
    char *col = strchr(host_port, ':');
    if (col) {
        *col = '\0';
        port = atoi(col + 1);
        if (port <= 0 || port > 65535) return NULL;
    }
    if (strlen(host_port) >= sizeof(host)) return NULL;
    memcpy(host, host_port, strlen(host_port) + 1u);

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return NULL;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) { WSACleanup(); return NULL; }
#else
    int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return NULL;
#endif
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host, &sa.sin_addr) != 1) {
        pkg_close_sock(s);
#ifdef _WIN32
        WSACleanup();
#endif
        return NULL;
    }
    if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        pkg_close_sock(s);
#ifdef _WIN32
        WSACleanup();
#endif
        return NULL;
    }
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
    if (!resp.data || resp.len < 12u || strstr(resp.data, " 200 ") == NULL) {
        strbuf_destroy(&resp);
        return NULL;
    }
    const char *sep = strstr(resp.data, "\r\n\r\n");
    if (!sep) { strbuf_destroy(&resp); return NULL; }
    size_t blen = resp.len - (size_t)((sep + 4) - resp.data);
    char *body = (char *)malloc(blen + 1u);
    if (!body) { strbuf_destroy(&resp); return NULL; }
    if (blen > 0) memcpy(body, sep + 4, blen);
    body[blen] = '\0';
    strbuf_destroy(&resp);
    if (out_len) *out_len = blen;
    return body;
}

static char *pkg_reg_read(const char *reg, const char *rel, size_t *out_len) {
    char url[512];
    size_t rl = strlen(reg);
    while (rl > 0 && reg[rl - 1] == '/') rl--;
    snprintf(url, sizeof(url), "%.*s/%s", (int)rl, reg, rel);
    if (strncmp(url, "http://", 7) == 0) return pkg_http_get(url, out_len);
    return pkg_read_file(url, out_len);
}

int driver_pkg(int argc, const char *const *argv) {
    if (argc < 1) {
        puts("Pemakaian: cz pkg <list|add <nama> <path>|fetch <nama> --registry=<url_atau_dir>|lock|verify> [--manifest=cz.toml]");
        return 1;
    }
    const char *sub = argv[0];
    const char *manifest = "cz.toml";
    const char *lock_path = "cz.lock";
    const char *registry = NULL;
    const char *cache_dir = ".cz_cache";
    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], "--manifest=", 11) == 0) manifest = argv[i] + 11;
        else if (strncmp(argv[i], "--lock=", 7) == 0) lock_path = argv[i] + 7;
        else if (strncmp(argv[i], "--registry=", 11) == 0) registry = argv[i] + 11;
        else if (strncmp(argv[i], "--cache=", 8) == 0) cache_dir = argv[i] + 8;
    }

    if (strcmp(sub, "fetch") == 0) {
        if (argc < 2 || !registry) {
            fprintf(stderr, "error[CZ072]: pemakaian: cz pkg fetch <nama> --registry=<url_atau_dir> [--cache=.cz_cache]\n");
            return 1;
        }
        const char *want_name = argv[1];
        size_t ilen = 0;
        char *idx = pkg_reg_read(registry, "index.txt", &ilen);
        if (!idx) {
            fprintf(stderr, "error[CZ070]: gagal membaca index.txt dari registry: %s\n", registry);
            return 1;
        }
        char want_ver[32] = "", want_sha[65] = "", rel_path[260] = "";
        bool found = false;
        char *p = idx;
        while (*p && !found) {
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
            if (strcmp(line, want_name) == 0) {
                snprintf(want_ver, sizeof(want_ver), "%s", b1 + 1);
                snprintf(want_sha, sizeof(want_sha), "%s", b2 + 1);
                snprintf(rel_path, sizeof(rel_path), "%s", b3 + 1);
                found = true;
            }
        }
        free(idx);
        if (!found) {
            fprintf(stderr, "error[CZ070]: paket '%s' tidak ada di registry\n", want_name);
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
        size_t mlen = 0;
        char *mraw = pkg_read_file(manifest, &mlen);
        if (mraw) {
            StrBuf sb;
            strbuf_init(&sb);
            strbuf_push_bytes(&sb, mraw, mlen);
            if (sb.len > 0 && sb.data[sb.len - 1] != '\n') strbuf_push_char(&sb, '\n');
            if (!pkg_has_deps_section(mraw)) strbuf_push_cstr(&sb, "\n[dependencies]\n");
            strbuf_push_fmt(&sb, "%s = \"%s\"\n", want_name, pkg_dir);
            (void)pkg_write_file(manifest, sb.data, sb.len);
            strbuf_destroy(&sb);
            free(mraw);
        }
        printf("PKG_FETCHED:%s@%s sha256=%s path=%s\n", want_name, want_ver, got_sha, dst_file);
        return 0;
    }

    if (strcmp(sub, "add") == 0) {
        if (argc < 3) {
            fprintf(stderr, "error[CZ072]: pemakaian: cz pkg add <nama> <path>\n");
            return 1;
        }
        const char *name = argv[1];
        const char *path = argv[2];
        char hash[65];
        if (!pkg_hash_entry(path, hash)) {
            fprintf(stderr, "error[CZ070]: paket lokal tidak ditemukan: %s\n", path);
            return 1;
        }
        size_t len = 0;
        char *raw = pkg_read_file(manifest, &len);
        if (!raw) {
            fprintf(stderr, "error[CZ070]: manifest tidak ditemukan: %s\n", manifest);
            return 1;
        }
        StrBuf sb;
        strbuf_init(&sb);
        strbuf_push_bytes(&sb, raw, len);
        if (sb.len > 0 && sb.data[sb.len - 1] != '\n') strbuf_push_char(&sb, '\n');
        if (!pkg_has_deps_section(raw)) strbuf_push_cstr(&sb, "\n[dependencies]\n");
        strbuf_push_fmt(&sb, "%s = \"%s\"\n", name, path);
        bool ok = pkg_write_file(manifest, sb.data, sb.len);
        strbuf_destroy(&sb);
        free(raw);
        if (!ok) return 1;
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
            strbuf_push_fmt(&sb, "%s|%s|%s\n", deps[i].name, deps[i].path, hash);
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
