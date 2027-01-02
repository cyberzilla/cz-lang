#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "build.h"
#include "design.h"
#include "embedded_std.h"
#include "lsp.h"
#include "pkg.h"
#include "preview.h"
#include "../backend/direct_emit.h"
#include "../backend/direct_rsrc.h"

#include "../common/arena.h"
#include "../common/diag.h"
#include "../common/str.h"
#include "../frontend/czi_parser.h"
#include "../frontend/lexer.h"
#include "../frontend/parser.h"
#include "../frontend/sema.h"
#include "../ir/ir_gen.h"
#include "../ir/ir_opt.h"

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
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static char *read_entire_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(f); return NULL; }
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; }
    buf[got] = '\0';
    *out_len = got;
    return buf;
}

static bool write_entire_file(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    size_t wrote = (len > 0) ? fwrite(data, 1, len, f) : 0;
    fclose(f);
    return wrote == len;
}

static void print_diags(const DiagList *diags) {
    if (!diags || diags->count == 0) return;
    StrBuf sb;
    strbuf_init(&sb);
    diag_format_all(diags, &sb);
    if (sb.data) fputs(sb.data, stderr);
    strbuf_destroy(&sb);
}

static bool has_ext(const char *path, const char *ext) {
    return str_ends_with(str_from_cstr(path), str_from_cstr(ext));
}

static void derive_path(const char *input, const char *new_ext, StrBuf *out) {
    strbuf_clear(out);
    const char *dot = strrchr(input, '.');
    const char *slash1 = strrchr(input, '/');
    const char *slash2 = strrchr(input, '\\');
    const char *last_slash = slash1 > slash2 ? slash1 : slash2;
    size_t base_len = (dot && (!last_slash || dot > last_slash))
        ? (size_t)(dot - input)
        : strlen(input);
    strbuf_push_bytes(out, input, base_len);
    strbuf_push_cstr(out, new_ext);
}

#ifdef _WIN32
static bool file_exists(const char *path) {
    DWORD attrs = GetFileAttributesA(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool find_on_path(const char *exe_name, StrBuf *out) {
    char buf[MAX_PATH];
    DWORD n = SearchPathA(NULL, exe_name, NULL, MAX_PATH, buf, NULL);
    if (n > 0 && n < MAX_PATH) {
        strbuf_clear(out);
        strbuf_push_cstr(out, buf);
        return true;
    }
    return false;
}

static bool find_newest_subdir_file(const char *base_dir, const char *rel_suffix, StrBuf *out) {
    StrBuf pattern;
    strbuf_init(&pattern);
    strbuf_push_fmt(&pattern, "%s\\*", base_dir);

    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern.data, &fd);
    strbuf_destroy(&pattern);
    if (h == INVALID_HANDLE_VALUE) return false;

    char best_name[MAX_PATH] = { 0 };
    StrBuf candidate;
    strbuf_init(&candidate);
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        if (fd.cFileName[0] == '.') continue;
        strbuf_clear(&candidate);
        strbuf_push_fmt(&candidate, "%s\\%s\\%s", base_dir, fd.cFileName, rel_suffix);
        if (file_exists(candidate.data) && strcmp(fd.cFileName, best_name) > 0) {
            size_t nlen = strlen(fd.cFileName);
            if (nlen >= MAX_PATH) nlen = MAX_PATH - 1u;
            memcpy(best_name, fd.cFileName, nlen);
            best_name[nlen] = '\0';
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    bool found = false;
    if (best_name[0] != '\0') {
        strbuf_clear(out);
        strbuf_push_fmt(out, "%s\\%s\\%s", base_dir, best_name, rel_suffix);
        found = true;
    }
    strbuf_destroy(&candidate);
    return found;
}

static bool locate_msvc_tool(const char *tool_exe, StrBuf *out) {
    if (strcmp(tool_exe, "link.exe") != 0 && find_on_path(tool_exe, out)) return true;
    static const char *MSVC_ROOTS[] = {
        "C:\\Program Files (x86)\\Microsoft Visual Studio\\18\\BuildTools\\VC\\Tools\\MSVC",
        "C:\\Program Files\\Microsoft Visual Studio\\2022\\BuildTools\\VC\\Tools\\MSVC",
        "C:\\Program Files\\Microsoft Visual Studio\\2022\\Community\\VC\\Tools\\MSVC",
        "C:\\Program Files (x86)\\Microsoft Visual Studio\\2019\\BuildTools\\VC\\Tools\\MSVC"
    };
    StrBuf rel;
    strbuf_init(&rel);
    strbuf_push_fmt(&rel, "bin\\Hostx64\\x64\\%s", tool_exe);
    bool found = false;
    for (size_t i = 0; i < sizeof(MSVC_ROOTS) / sizeof(MSVC_ROOTS[0]); i++) {
        if (find_newest_subdir_file(MSVC_ROOTS[i], rel.data, out)) { found = true; break; }
    }
    strbuf_destroy(&rel);
    return found;
}

static bool locate_winsdk_um_x64(StrBuf *out) {
    StrBuf k32;
    strbuf_init(&k32);
    bool ok = find_newest_subdir_file("C:\\Program Files (x86)\\Windows Kits\\10\\Lib",
                                      "um\\x64\\kernel32.lib", &k32);
    if (ok) {
        const char *suffix = "\\kernel32.lib";
        size_t slen = strlen(suffix);
        if (k32.len > slen) {
            strbuf_clear(out);
            strbuf_push_bytes(out, k32.data, k32.len - slen);
        }
    }
    strbuf_destroy(&k32);
    return ok;
}

static int run_process(const char *cmd_line) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);

    size_t len = strlen(cmd_line);
    char *mutable_cmd = (char *)malloc(len + 1u);
    if (!mutable_cmd) return -1;
    memcpy(mutable_cmd, cmd_line, len + 1u);

    BOOL ok = CreateProcessA(NULL, mutable_cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(mutable_cmd);
    if (!ok) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)exit_code;
}

static int run_process_capture(const char *cmd_line, StrBuf *out_stdout) {
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;

    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    size_t len = strlen(cmd_line);
    char *mutable_cmd = (char *)malloc(len + 1u);
    if (!mutable_cmd) { CloseHandle(rd); CloseHandle(wr); return -1; }
    memcpy(mutable_cmd, cmd_line, len + 1u);

    BOOL ok = CreateProcessA(NULL, mutable_cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(mutable_cmd);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return -1; }

    char chunk[512];
    DWORD got = 0;
    while (ReadFile(rd, chunk, sizeof(chunk), &got, NULL) && got > 0) {
        strbuf_push_bytes(out_stdout, chunk, got);
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)exit_code;
}
#else
static bool file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int run_process_capture_posix(const char *bin_path, StrBuf *out_stdout) {
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        char *args[2];
        args[0] = (char *)bin_path;
        args[1] = NULL;
        execv(bin_path, args);
        _exit(127);
    }
    close(pfd[1]);
    char chunk[512];
    for (;;) {
        ssize_t got = read(pfd[0], chunk, sizeof(chunk));
        if (got > 0) {
            strbuf_push_bytes(out_stdout, chunk, (size_t)got);
        } else if (got < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}
#endif

#ifdef _WIN32
static void append_unique_lib(StrBuf *libs_arg, StrView lib_name) {
    StrBuf item, quoted;
    strbuf_init(&item);
    strbuf_init(&quoted);
    if (str_ends_with(lib_name, str_from_cstr(".dll")) ||
        str_ends_with(lib_name, str_from_cstr(".DLL"))) {
        strbuf_push_bytes(&item, lib_name.data, lib_name.len - 4u);
        strbuf_push_cstr(&item, ".lib");
    } else {
        strbuf_push_view(&item, lib_name);
    }
    strbuf_push_fmt(&quoted, "\"%s\"", item.data);
    if (!libs_arg->data || strstr(libs_arg->data, quoted.data) == NULL) {
        strbuf_push_fmt(libs_arg, " %s", quoted.data);
    }
    strbuf_destroy(&item);
    strbuf_destroy(&quoted);
}
#endif

typedef struct LoadedModules {
    char **paths;
    char **sources;
    size_t count;
    size_t cap;
} LoadedModules;

static bool lm_has(const LoadedModules *lm, const char *path) {
    for (size_t i = 0; i < lm->count; i++) {
        if (strcmp(lm->paths[i], path) == 0) return true;
    }
    return false;
}

static void lm_add(LoadedModules *lm, const char *path, char *src_owned) {
    if (lm->count == lm->cap) {
        size_t nc = lm->cap ? lm->cap * 2u : 8u;
        char **np = (char **)malloc(nc * sizeof(char *));
        char **ns = (char **)malloc(nc * sizeof(char *));
        if (!np || !ns) {
            free(np);
            free(ns);
            free(src_owned);
            return;
        }
        if (lm->count > 0) {
            memcpy(np, lm->paths, lm->count * sizeof(char *));
            memcpy(ns, lm->sources, lm->count * sizeof(char *));
        }
        free(lm->paths);
        free(lm->sources);
        lm->paths = np;
        lm->sources = ns;
        lm->cap = nc;
    }
    size_t len = strlen(path);
    char *pc = (char *)malloc(len + 1u);
    if (!pc) return;
    memcpy(pc, path, len + 1u);
    lm->paths[lm->count] = pc;
    lm->sources[lm->count] = src_owned;
    lm->count++;
}

static void lm_destroy(LoadedModules *lm) {
    for (size_t i = 0; i < lm->count; i++) {
        free(lm->paths[i]);
        free(lm->sources[i]);
    }
    free(lm->paths);
    free(lm->sources);
    memset(lm, 0, sizeof(*lm));
}

static void get_dir_of(const char *path, StrBuf *out) {
    strbuf_clear(out);
    const char *s1 = strrchr(path, '/');
    const char *s2 = strrchr(path, '\\');
    const char *last = s1 > s2 ? s1 : s2;
    if (last) {
        strbuf_push_bytes(out, path, (size_t)(last - path));
    } else {
        strbuf_push_char(out, '.');
    }
}

static bool resolve_module_path(const char *importer_path, StrView mod_path, StrBuf *out_path) {
    StrBuf rel;
    strbuf_init(&rel);
    for (size_t i = 0; i < mod_path.len; i++) {
        strbuf_push_char(&rel, (mod_path.data[i] == '.') ? '/' : mod_path.data[i]);
    }
    strbuf_push_cstr(&rel, ".cz");

    StrBuf dir, cand;
    strbuf_init(&dir);
    strbuf_init(&cand);
    get_dir_of(importer_path, &dir);

    /* 1. Relative to importing file's directory. */
    strbuf_push_fmt(&cand, "%s/%s", dir.data, rel.data);
    if (file_exists(cand.data)) {
        strbuf_clear(out_path); strbuf_push_view(out_path, strbuf_view(&cand));
        strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand);
        return true;
    }

    /* 2. Relative to current working directory (e.g. std/fs.cz). */
    if (file_exists(rel.data)) {
        strbuf_clear(out_path); strbuf_push_view(out_path, strbuf_view(&rel));
        strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand);
        return true;
    }

#ifdef _WIN32
    /* 3. Relative to cz.exe dir (flat package) or parent (build/cz.exe / bin/cz.exe). */
    char exe_buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe_buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        StrBuf exe_dir;
        strbuf_init(&exe_dir);
        get_dir_of(exe_buf, &exe_dir);
        strbuf_clear(&cand);
        strbuf_push_fmt(&cand, "%s/%s", exe_dir.data, rel.data);
        if (file_exists(cand.data)) {
            strbuf_destroy(&exe_dir);
            strbuf_clear(out_path); strbuf_push_view(out_path, strbuf_view(&cand));
            strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand);
            return true;
        }
        strbuf_clear(&cand);
        strbuf_push_fmt(&cand, "%s/../%s", exe_dir.data, rel.data);
        strbuf_destroy(&exe_dir);
        if (file_exists(cand.data)) {
            strbuf_clear(out_path); strbuf_push_view(out_path, strbuf_view(&cand));
            strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand);
            return true;
        }
    }
#endif

    strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand);
    /* 4. Fallback ke stdlib yang di-embed di dalam cz.exe (single-binary mandiri). */
    const EmbeddedStdMod *emb = embedded_std_find(mod_path.data, mod_path.len);
    if (emb) {
        strbuf_clear(out_path);
        strbuf_push_cstr(out_path, emb->virt_path);
        return true;
    }
    return false;
}

typedef struct DeclVec {
    Decl **items;
    size_t count;
    size_t cap;
} DeclVec;

static void declvec_push(DeclVec *dv, Decl *d) {
    if (dv->count == dv->cap) {
        size_t nc = dv->cap ? dv->cap * 2u : 32u;
        Decl **grown = (Decl **)realloc(dv->items, nc * sizeof(Decl *));
        if (!grown) return;
        dv->items = grown;
        dv->cap = nc;
    }
    dv->items[dv->count++] = d;
}

static bool load_program_recursive(
    const char *path,
    TargetInfo tinfo,
    Arena *arena,
    DiagList *diags,
    LoadedModules *loaded,
    DeclVec *all_decls,
    bool is_root
) {
    if (lm_has(loaded, path)) return true;

    size_t len = 0;
    char *raw = NULL;
    const EmbeddedStdMod *emb = embedded_std_find(path, strlen(path));
    if (emb) {
        raw = embedded_std_materialize(emb, &len);
    } else {
        raw = read_entire_file(path, &len);
    }
    if (!raw) {
        SourceSpan sp = { str_from_cstr(path), 1, 1, 0, 1 };
        diag_error(diags, 70, sp, str_view("", 0), "file sumber/modul tidak ditemukan: %s", path);
        return false;
    }
    lm_add(loaded, path, raw);

    StrView fview = str_from_cstr(loaded->paths[loaded->count - 1u]);
    StrView sview = str_view(raw, len);

    Lexer lex;
    TokenVec toks;
    Program prog;
    memset(&toks, 0, sizeof(toks));
    memset(&prog, 0, sizeof(prog));

    lexer_init(&lex, fview, sview, LEX_MODE_CZ, diags);
    if (!lexer_tokenize_all(&lex, &toks) || diag_has_errors(diags)) {
        token_vec_destroy(&toks);
        return false;
    }
    bool ok = parse_program_for_target(&toks, sview, tinfo, arena, diags, &prog);
    token_vec_destroy(&toks);
    if (!ok) return false;

    for (size_t i = 0; i < prog.decl_count; i++) {
        Decl *d = prog.decls[i];
        if (d->kind == DECL_USE && !d->as.use_decl.is_ui) {
            StrBuf mod_file;
            strbuf_init(&mod_file);
            if (!resolve_module_path(path, d->as.use_decl.mod_path, &mod_file)) {
                diag_error(diags, 70, d->span, sview, "modul '%.*s' tidak ditemukan",
                           (int)d->as.use_decl.mod_path.len, d->as.use_decl.mod_path.data);
                strbuf_destroy(&mod_file);
                return false;
            }
            bool mok = load_program_recursive(mod_file.data, tinfo, arena, diags, loaded, all_decls, false);
            strbuf_destroy(&mod_file);
            if (!mok) return false;
            declvec_push(all_decls, d); /* keep DECL_USE for alias lookup in sema */
        } else {
            if (!is_root && d->kind == DECL_FN && str_eq_cstr(d->name, "main")) {
                continue; /* ignore standalone main() inside imported module */
            }
            declvec_push(all_decls, d);
        }
    }
    return true;
}

static bool target_is_arm64(const BuildOptions *opts) {
    return opts->target && strcmp(opts->target, "linux-arm64") == 0;
}

static void write_linux_app_metadata(const char *exe_path, const IrModule *ir) {
    if (!exe_path || !ir || !ir->ui_doc || ir->ui_doc->decl_count == 0) return;
    if (ir->app_meta.no_rsrc) return;
    const char *title = "Cz-lang App";
    size_t tlen = 11u;
    if (ir->app_meta.app_name && ir->app_meta.app_name[0] != '\0') {
        title = ir->app_meta.app_name;
        tlen = strlen(title);
    } else {
        for (size_t di = 0; di < ir->ui_doc->decl_count; di++) {
            const CziDecl *d = ir->ui_doc->decls[di];
            if (d && !d->is_component) {
                const CziProp *tp = czi_find_prop(d->props, d->prop_count, "title");
                if (tp && tp->kind == CZI_VAL_STRING && tp->str_val.len > 0) {
                    title = tp->str_val.data;
                    tlen = tp->str_val.len;
                    break;
                }
            }
        }
    }
    const char *ver = (ir->app_meta.app_version && ir->app_meta.app_version[0] != '\0')
        ? ir->app_meta.app_version : "1.0";
    const char *company = (ir->app_meta.company && ir->app_meta.company[0] != '\0')
        ? ir->app_meta.company : "Cz-lang";
    const char *base = exe_path;
    for (size_t i = strlen(exe_path); i > 0; i--) {
        if (exe_path[i - 1u] == '/' || exe_path[i - 1u] == '\\') { base = exe_path + i; break; }
    }
    StrBuf desk, dpath;
    strbuf_init(&desk); strbuf_init(&dpath);
    strbuf_push_fmt(&desk,
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Version=1.0\n"
        "Name=%.*s\n"
        "Comment=%s (%s)\n"
        "Exec=./%s\n"
        "Icon=%s.svg\n"
        "Terminal=false\n"
        "Categories=Utility;\n",
        (int)tlen, title, company, ver, base, base);
    strbuf_push_fmt(&dpath, "%s.desktop", exe_path);
    (void)write_entire_file(dpath.data, desk.data, desk.len);
    strbuf_destroy(&desk); strbuf_destroy(&dpath);

    static const char SVG_ICON[] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 64 64\">"
        "<defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\">"
        "<stop offset=\"0%\" stop-color=\"#2563EB\"/>"
        "<stop offset=\"100%\" stop-color=\"#0F172A\"/>"
        "</linearGradient></defs>"
        "<rect x=\"2\" y=\"2\" width=\"60\" height=\"60\" rx=\"14\" fill=\"url(#g)\" stroke=\"#60A5FA\" stroke-width=\"3\"/>"
        "<text x=\"32\" y=\"42\" text-anchor=\"middle\" font-family=\"sans-serif\" font-weight=\"bold\" font-size=\"28\" fill=\"#FFFFFF\">CZ</text>"
        "</svg>\n";
    StrBuf ipath;
    strbuf_init(&ipath);
    strbuf_push_fmt(&ipath, "%s.svg", exe_path);
    (void)write_entire_file(ipath.data, SVG_ICON, sizeof(SVG_ICON) - 1u);
    strbuf_destroy(&ipath);
}

static bool target_is_win_arm64(const BuildOptions *opts) {
    return opts->target && strcmp(opts->target, "win-arm64") == 0;
}

static bool target_is_x86(const BuildOptions *opts) {
    return opts->target &&
           (strcmp(opts->target, "win-x86") == 0 || strcmp(opts->target, "linux-x86") == 0);
}

static bool target_is_linux(const BuildOptions *opts) {
    return opts->target &&
           (strcmp(opts->target, "linux-x64") == 0 ||
            strcmp(opts->target, "linux-x86") == 0 ||
            strcmp(opts->target, "linux-arm64") == 0);
}

#ifdef _WIN32
static bool find_ui_pal_obj(StrBuf *out) {
    static const char *CANDS[] = {
        "build/cz_ui_win.obj",
        "../build/cz_ui_win.obj"
    };
    for (size_t i = 0; i < sizeof(CANDS) / sizeof(CANDS[0]); i++) {
        if (file_exists(CANDS[i])) {
            strbuf_clear(out);
            strbuf_push_cstr(out, CANDS[i]);
            return true;
        }
    }
    char exe_buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe_buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        StrBuf ed, cand;
        strbuf_init(&ed); strbuf_init(&cand);
        get_dir_of(exe_buf, &ed);
        static const char *REL_OBJ[] = {
            "%s\\cz_ui_win.obj",
            "%s\\..\\lib\\cz_ui_win.obj",
            "%s\\..\\build\\cz_ui_win.obj"
        };
        for (size_t i = 0; i < sizeof(REL_OBJ) / sizeof(REL_OBJ[0]); i++) {
            strbuf_clear(&cand);
            strbuf_push_fmt(&cand, REL_OBJ[i], ed.data);
            if (file_exists(cand.data)) {
                strbuf_clear(out);
                strbuf_push_view(out, strbuf_view(&cand));
                strbuf_destroy(&ed); strbuf_destroy(&cand);
                return true;
            }
        }
        strbuf_destroy(&ed); strbuf_destroy(&cand);
    }
    (void)out;
    return false;
}

static bool find_zig_exe(StrBuf *out) {
    if (find_on_path("zig.exe", out)) return true;
    const char *known = "C:\\zig-x86_64-windows-0.17.1\\zig.exe";
    if (file_exists(known)) {
        strbuf_clear(out);
        strbuf_push_cstr(out, known);
        return true;
    }
    (void)out;
    return false;
}

static bool find_linux_pal_file(const char *fname, StrBuf *out) {
    StrBuf cand;
    strbuf_init(&cand);
    strbuf_push_fmt(&cand, "pal/linux/%s", fname);
    if (file_exists(cand.data)) { strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand)); strbuf_destroy(&cand); return true; }
    strbuf_clear(&cand);
    strbuf_push_fmt(&cand, "../pal/linux/%s", fname);
    if (file_exists(cand.data)) { strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand)); strbuf_destroy(&cand); return true; }
    char exe_buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe_buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        StrBuf ed;
        strbuf_init(&ed);
        get_dir_of(exe_buf, &ed);
        strbuf_clear(&cand);
        strbuf_push_fmt(&cand, "%s/pal/linux/%s", ed.data, fname);
        if (file_exists(cand.data)) {
            strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand));
            strbuf_destroy(&ed); strbuf_destroy(&cand); return true;
        }
        strbuf_clear(&cand);
        strbuf_push_fmt(&cand, "%s/../pal/linux/%s", ed.data, fname);
        if (file_exists(cand.data)) {
            strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand));
            strbuf_destroy(&ed); strbuf_destroy(&cand); return true;
        }
        strbuf_destroy(&ed);
    }
    strbuf_destroy(&cand);
    return false;
}
#endif

static bool target_is_wasm(const BuildOptions *opts) {
    return opts->target && strcmp(opts->target, "wasm32") == 0;
}

static bool target_is_macos(const BuildOptions *opts) {
    return opts->target && (strcmp(opts->target, "macos-x64") == 0 || strcmp(opts->target, "macos-arm64") == 0);
}

static bool target_is_macos_arm64(const BuildOptions *opts) {
    return opts->target && strcmp(opts->target, "macos-arm64") == 0;
}

static bool target_is_android(const BuildOptions *opts) {
    return opts->target && (strcmp(opts->target, "android-arm64") == 0 || strcmp(opts->target, "android-x64") == 0);
}

static bool target_is_android_arm64(const BuildOptions *opts) {
    return opts->target && strcmp(opts->target, "android-arm64") == 0;
}

static bool compile_internal(
    const BuildOptions *opts,
    const char *input_path,
    const char *out_exe_override,
    DiagList *diags_out,
    StrBuf *out_exe_path
) {
    bool is_wasm = target_is_wasm(opts);
    bool is_macos = target_is_macos(opts);
    bool is_android = target_is_android(opts);
    bool is_x86 = target_is_x86(opts);
    bool is_win_arm64 = target_is_win_arm64(opts);
    const BackendTarget *backend = (is_wasm || is_macos || is_android || is_x86 || is_win_arm64) ? NULL : backend_find(opts->target);
    if (!is_wasm && !is_macos && !is_android && !is_x86 && !is_win_arm64 && !backend) {
        SourceSpan sp = { str_from_cstr(input_path), 1, 1, 0, 1 };
        diag_error(diags_out, 50, sp, str_view("", 0), "target belum didukung: %s", opts->target ? opts->target : "<null>");
        return false;
    }

    Arena arena;
    LoadedModules loaded;
    DeclVec all_decls;
    Program prog;
    SemaResult sema;
    IrModule ir;
    StrBuf asm_buf;
    CziDoc ui_doc;
    const CziDoc *ui_doc_ptr = NULL;
    bool ok = false;

    arena_init(&arena, 64u * 1024u);
    memset(&loaded, 0, sizeof(loaded));
    memset(&all_decls, 0, sizeof(all_decls));
    memset(&prog, 0, sizeof(prog));
    memset(&sema, 0, sizeof(sema));
    memset(&ir, 0, sizeof(ir));
    memset(&ui_doc, 0, sizeof(ui_doc));
    strbuf_init(&asm_buf);

    bool is_linux = target_is_linux(opts);
    bool is_arm64 = target_is_arm64(opts);
    bool is_android_arm64 = target_is_android_arm64(opts);
    bool is_macos_arm64 = target_is_macos_arm64(opts);
    TargetInfo tinfo = {
        is_wasm ? "wasm" : (is_macos ? "macos" : (is_android ? "android" : (is_linux ? "linux" : "windows"))),
        is_wasm ? "wasm32" : (is_x86 ? "x86" : ((is_arm64 || is_android_arm64 || is_win_arm64 || is_macos_arm64) ? "aarch64" : "x86_64"))
    };
    StrView file_view = str_from_cstr(input_path);
    StrView src_view = str_view("", 0);

    if (has_ext(input_path, ".czi")) {
        /* Standalone design-first *.czi build (zero *.cz required!). */
        size_t len = 0;
        char *raw = read_entire_file(input_path, &len);
        if (!raw) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 70, sp, src_view, "file *.czi tidak ditemukan: %s", input_path);
            goto cleanup;
        }
        lm_add(&loaded, input_path, raw);
        file_view = str_from_cstr(loaded.paths[0]);
        src_view = str_view(raw, len);
        if (!parse_czi(file_view, src_view, &arena, diags_out, &ui_doc)) goto cleanup;
        ui_doc_ptr = &ui_doc;
    } else {
        if (!load_program_recursive(input_path, tinfo, &arena, diags_out, &loaded, &all_decls, true)) {
            goto cleanup;
        }
        file_view = str_from_cstr(loaded.paths[0]);
        src_view = str_from_cstr(loaded.sources[0]);

        /* Load `use ui "file.czi"` if declared. */
        for (size_t i = 0; i < all_decls.count; i++) {
            const Decl *d = all_decls.items[i];
            if (d->kind != DECL_USE || !d->as.use_decl.is_ui) continue;
            StrBuf dir, czi_path;
            strbuf_init(&dir); strbuf_init(&czi_path);
            get_dir_of(input_path, &dir);
            strbuf_push_fmt(&czi_path, "%s/%.*s", dir.data, (int)d->as.use_decl.ui_path.len, d->as.use_decl.ui_path.data);
            size_t clen = 0;
            char *craw = read_entire_file(czi_path.data, &clen);
            if (!craw) {
                diag_error(diags_out, 40, d->span, src_view, "file *.czi tidak ditemukan: %s", czi_path.data);
                strbuf_destroy(&dir); strbuf_destroy(&czi_path);
                goto cleanup;
            }
            lm_add(&loaded, czi_path.data, craw);
            bool cok = parse_czi(str_from_cstr(loaded.paths[loaded.count - 1u]), str_view(craw, clen), &arena, diags_out, &ui_doc);
            strbuf_destroy(&dir); strbuf_destroy(&czi_path);
            if (!cok) goto cleanup;
            ui_doc_ptr = &ui_doc;
            break;
        }
    }

    prog.arena = &arena;
    prog.decl_count = all_decls.count;
    if (all_decls.count > 0) {
        prog.decls = (Decl **)arena_alloc(&arena, all_decls.count * sizeof(Decl *), 8u);
        memcpy(prog.decls, all_decls.items, all_decls.count * sizeof(Decl *));
    }

    sema.target_arch = tinfo.arch;
    if (!sema_analyze_with_ui(&prog, ui_doc_ptr, src_view, diags_out, &sema)) goto cleanup;
    if (!ir_generate_with_ui_ex(&prog, &sema, ui_doc_ptr, opts->safe_mode, src_view, diags_out, &ir)) goto cleanup;
    ir.app_meta.no_rsrc = opts->no_rsrc;
    ir.app_meta.debug_info = opts->debug_info;
    ir.app_meta.strip_symbols = opts->strip_symbols;
    ir.app_meta.app_name = opts->app_name;
    ir.app_meta.app_version = opts->app_version;
    ir.app_meta.company = opts->app_company;
    ir.app_meta.icon_path = opts->icon_path;
    if (opts->icon_path && opts->icon_path[0] != '\0' && !opts->no_rsrc) {
        FILE *icf = fopen(opts->icon_path, "rb");
        if (!icf) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 76, sp, src_view, "file ikon tidak ditemukan: %s", opts->icon_path);
            goto cleanup;
        }
        fclose(icf);
        if (!cz_ico_validate_file(opts->icon_path)) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 76, sp, src_view, "file ikon .ico tidak valid atau rusak: %s", opts->icon_path);
            goto cleanup;
        }
    }
    ir.is_shared_lib = (opts->subsystem == SUBSYSTEM_SHARED);
    ir.is_android = is_android;
    ir.exports_filter = opts->exports_filter;
    if (ir.is_shared_lib && ir.exports_filter && ir.exports_filter[0] != '\0') {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        if (!cz_apply_exports_filter(&ir, ir.exports_filter, sp, src_view, diags_out)) goto cleanup;
    }
    ir.export_roots_only = is_wasm || ir.is_shared_lib;
    if (opts->opt_level > 0) {
        ir_optimize_ex(&ir, opts->opt_level);
        ir_shake_unused(&ir);
    }
    if (opts->borrow_check) {
        if (!ir_borrow_check(&ir, src_view, diags_out)) goto cleanup;
    }
    if (opts->cmd != CMD_EMIT_ASM && ir.main_func_index >= 0 && ui_doc_ptr != NULL && !ir.is_shared_lib) {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        diag_warn(diags_out, 105, sp, src_view,
                  "file GUI ('use ui') mendefinisikan 'fn main()'; pada mode --direct ini akan melewati cz_ui_run() dan jendela tidak muncul (hapus fn main())");
    }
    if (ir.is_shared_lib && opts->cmd == CMD_RUN) {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        diag_error(diags_out, 55, sp, src_view, "library bersama (--mode=dll/so/dylib) tidak dapat dijalankan langsung dengan 'cz run'");
        goto cleanup;
    }
    if (opts->cmd != CMD_EMIT_ASM && ir.is_shared_lib) {
        uint32_t *exp_idx = NULL, exp_cnt = 0;
        bool cok = cz_collect_exports(&ir, &exp_idx, &exp_cnt);
        free(exp_idx);
        if (!cok || (exp_cnt == 0u && !(is_android && ir.ui_doc != NULL))) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 34, sp, src_view, "shared library (--mode=dll/so/dylib) wajib mengekspor minimal satu fungsi");
            goto cleanup;
        }
    } else if (opts->cmd != CMD_EMIT_ASM && ir.main_func_index < 0 && !ui_doc_ptr) {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        diag_error(diags_out, 34, sp, src_view, "program CLI wajib memiliki fungsi 'fn main()'");
        goto cleanup;
    }

    AsmDialect dialect = ASM_DIALECT_NASM;
#ifdef _WIN32
    StrBuf nasm_path, ml64_path, zig_path, link_path, lib_dir;
    strbuf_init(&nasm_path); strbuf_init(&ml64_path); strbuf_init(&zig_path);
    strbuf_init(&link_path); strbuf_init(&lib_dir);
    bool have_nasm = find_on_path("nasm.exe", &nasm_path);
    bool have_ml64 = locate_msvc_tool("ml64.exe", &ml64_path);
    bool have_zig  = find_zig_exe(&zig_path);
    if (is_linux) {
        if (is_arm64) {
            dialect = ASM_DIALECT_GAS;
        } else if (opts->asm_tool == ASM_TOOL_NASM || (opts->cmd == CMD_EMIT_ASM && have_nasm)) {
            dialect = ASM_DIALECT_NASM;
        } else if (opts->cmd == CMD_EMIT_ASM && opts->asm_tool != ASM_TOOL_ML64) {
            dialect = ASM_DIALECT_NASM;
        } else if (have_zig) {
            dialect = ASM_DIALECT_GAS;
        } else {
            dialect = ASM_DIALECT_NASM;
        }
    } else if (opts->asm_tool == ASM_TOOL_NASM) dialect = ASM_DIALECT_NASM;
    else if (opts->asm_tool == ASM_TOOL_ML64)   dialect = ASM_DIALECT_MASM;
    else dialect = (opts->cmd == CMD_EMIT_ASM || have_nasm) ? ASM_DIALECT_NASM : (have_ml64 ? ASM_DIALECT_MASM : ASM_DIALECT_NASM);
#else
    if (opts->asm_tool == ASM_TOOL_ML64) dialect = ASM_DIALECT_MASM;
#endif

    if (opts->cmd == CMD_BUILD || opts->cmd == CMD_RUN) {
        if (ir.is_shared_lib || is_wasm || is_macos || is_android || is_x86 || is_win_arm64 || opts->asm_tool == ASM_TOOL_DIRECT) {
            const char *def_ext = ir.is_shared_lib
                ? (is_macos ? ".dylib" : ((is_linux || is_android) ? ".so" : ".dll"))
                : (is_wasm ? ".wasm" : (is_macos ? ".macho" : ((is_linux || is_android) ? ".elf" : ".exe")));
            if (out_exe_override) { strbuf_clear(out_exe_path); strbuf_push_cstr(out_exe_path, out_exe_override); }
            else if (opts->out_path) { strbuf_clear(out_exe_path); strbuf_push_cstr(out_exe_path, opts->out_path); }
            else derive_path(input_path, def_ext, out_exe_path);
            if (ir.is_shared_lib) ir.shared_lib_name = cz_path_basename(out_exe_path->data);

            DirectBin dbin;
            DirectBin pdb_bin;
            memset(&pdb_bin, 0, sizeof(pdb_bin));
            StrBuf map_buf;
            StrBuf pdb_name_buf;
            strbuf_init(&map_buf);
            strbuf_init(&pdb_name_buf);
            if (opts->debug_info && !is_linux && !is_android && !is_macos && !is_wasm && !is_x86 && !is_win_arm64) {
                const char *bn = out_exe_path->data;
                for (const char *p = out_exe_path->data; *p; p++) {
                    if (*p == '/' || *p == '\\') bn = p + 1;
                }
                size_t bl = strlen(bn);
                if (bl > 4u && (strcmp(bn + bl - 4u, ".exe") == 0 || strcmp(bn + bl - 4u, ".EXE") == 0)) bl -= 4u;
                strbuf_push_fmt(&pdb_name_buf, "%.*s.pdb", (int)bl, bn);
                ir.app_meta.pdb_name = pdb_name_buf.data;
            }
            bool dok = is_wasm  ? direct_emit_wasm32(&ir, &dbin, diags_out)
                     : is_macos_arm64 ? direct_emit_macho_arm64(&ir, opts->opt_level, &dbin, diags_out)
                     : is_macos ? direct_emit_macho_x64(&ir, opts->opt_level, &dbin, diags_out)
                     : is_win_arm64 ? direct_emit_pe_arm64(&ir, opts->opt_level,
                                                           opts->mode_explicit ? (opts->subsystem == SUBSYSTEM_WINDOWS ? 2u : 3u) : 0u,
                                                           &dbin, diags_out)
                     : (is_x86 && is_linux) ? direct_emit_elf32_x86_ui(&ir, opts->opt_level, (uint32_t)opts->ui_mode, &dbin, diags_out)
                     : is_x86   ? direct_emit_pe32(&ir, opts->opt_level,
                                                   opts->mode_explicit ? (opts->subsystem == SUBSYSTEM_WINDOWS ? 2u : 3u) : 0u,
                                                   opts->aslr, &dbin, &map_buf, diags_out)
                     : (is_arm64 || is_android_arm64) ? direct_emit_elf64_arm64_ui(&ir, opts->opt_level, (uint32_t)opts->ui_mode, &dbin, diags_out)
                     : (is_linux || is_android) ? direct_emit_elf64_x64_ui(&ir, opts->opt_level, (uint32_t)opts->ui_mode, &dbin, diags_out)
                                : direct_emit_pe64_pdb(&ir, opts->opt_level,
                                                       opts->mode_explicit ? (opts->subsystem == SUBSYSTEM_WINDOWS ? 2u : 3u) : 0u,
                                                       &dbin, &map_buf, opts->debug_info ? &pdb_bin : NULL, diags_out);
            if (!dok) { strbuf_destroy(&pdb_name_buf); strbuf_destroy(&map_buf); direct_bin_destroy(&pdb_bin); direct_bin_destroy(&dbin); goto win_cleanup; }
            if (!write_entire_file(out_exe_path->data, (const char *)dbin.data, dbin.len)) {
                SourceSpan sp = { file_view, 1, 1, 0, 1 };
                diag_error(diags_out, 76, sp, src_view, "gagal menulis binary langsung: %s", out_exe_path->data);
                strbuf_destroy(&pdb_name_buf);
                strbuf_destroy(&map_buf);
                direct_bin_destroy(&pdb_bin);
                direct_bin_destroy(&dbin);
                goto win_cleanup;
            }
#ifndef _WIN32
            if (is_linux || is_android || is_macos) chmod(out_exe_path->data, 0755);
#endif
            if (ir.is_shared_lib && !is_linux && !is_android && !is_macos && !is_wasm) {
                (void)cz_write_def_file(out_exe_path->data, &ir, ir.shared_lib_name);
            }
            if (!is_linux && !is_android && !is_macos && !is_wasm && pdb_bin.len > 0) {
                StrBuf pdb_path;
                strbuf_init(&pdb_path);
                size_t ol = strlen(out_exe_path->data);
                if (ol > 4u && (strcmp(out_exe_path->data + ol - 4u, ".exe") == 0 || strcmp(out_exe_path->data + ol - 4u, ".EXE") == 0)) ol -= 4u;
                strbuf_push_fmt(&pdb_path, "%.*s.pdb", (int)ol, out_exe_path->data);
                (void)write_entire_file(pdb_path.data, (const char *)pdb_bin.data, pdb_bin.len);
                strbuf_destroy(&pdb_path);
            }
            if (!is_linux && !is_android && !is_macos && !is_wasm && map_buf.len > 0) {
                StrBuf map_path;
                strbuf_init(&map_path);
                strbuf_push_fmt(&map_path, "%s.cz.map", out_exe_path->data);
                (void)write_entire_file(map_path.data, map_buf.data, map_buf.len);
                strbuf_destroy(&map_path);
            } else if (is_wasm && opts->bindgen) {
                const char *bn = out_exe_path->data;
                for (const char *p = out_exe_path->data; *p; p++) {
                    if (*p == '/' || *p == '\\') bn = p + 1;
                }
                StrBuf js_buf, dts_buf, js_path, dts_path;
                strbuf_init(&js_buf); strbuf_init(&dts_buf);
                strbuf_init(&js_path); strbuf_init(&dts_path);
                if (direct_emit_wasm32_bindgen(&ir, bn, &js_buf, &dts_buf)) {
                    derive_path(out_exe_path->data, ".js", &js_path);
                    derive_path(out_exe_path->data, ".d.ts", &dts_path);
                    if (!write_entire_file(js_path.data, js_buf.data ? js_buf.data : "", js_buf.len) ||
                        !write_entire_file(dts_path.data, dts_buf.data ? dts_buf.data : "", dts_buf.len)) {
                        SourceSpan sp = { file_view, 1, 1, 0, 1 };
                        diag_error(diags_out, 76, sp, src_view, "gagal menulis output --bindgen (.js/.d.ts)");
                        strbuf_destroy(&js_buf); strbuf_destroy(&dts_buf);
                        strbuf_destroy(&js_path); strbuf_destroy(&dts_path);
                        strbuf_destroy(&pdb_name_buf); strbuf_destroy(&map_buf);
                        direct_bin_destroy(&pdb_bin); direct_bin_destroy(&dbin);
                        goto win_cleanup;
                    }
                }
                strbuf_destroy(&js_buf); strbuf_destroy(&dts_buf);
                strbuf_destroy(&js_path); strbuf_destroy(&dts_path);
            } else if (is_wasm && ir.ui_doc != NULL) {
                const char *bn = out_exe_path->data;
                for (const char *p = out_exe_path->data; *p; p++) {
                    if (*p == '/' || *p == '\\') bn = p + 1;
                }
                StrBuf html_buf, html_path;
                strbuf_init(&html_buf); strbuf_init(&html_path);
                if (direct_emit_wasm32_czi_html(&ir, bn, &html_buf)) {
                    derive_path(out_exe_path->data, ".html", &html_path);
                    (void)write_entire_file(html_path.data, html_buf.data ? html_buf.data : "", html_buf.len);
                }
                strbuf_destroy(&html_buf); strbuf_destroy(&html_path);
            } else if (is_linux && ir.ui_doc != NULL) {
                write_linux_app_metadata(out_exe_path->data, &ir);
            }
            strbuf_destroy(&pdb_name_buf);
            strbuf_destroy(&map_buf);
            direct_bin_destroy(&pdb_bin);
            direct_bin_destroy(&dbin);
            ok = true;
            goto win_cleanup;
        }
    }

    if (!backend) {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        diag_error(diags_out, 50, sp, src_view, "emit-asm belum didukung untuk target '%s' (gunakan cz build)", opts->target ? opts->target : "<null>");
        goto win_cleanup;
    }
    BackendOpts bopts = { dialect, opts->subsystem, opts->opt_level };
    if (!backend->emit(&ir, &bopts, &asm_buf, diags_out)) goto win_cleanup;

    if (opts->cmd == CMD_EMIT_ASM) {
        if (opts->out_path) {
            if (!write_entire_file(opts->out_path, asm_buf.data ? asm_buf.data : "", asm_buf.len)) {
                SourceSpan sp = { file_view, 1, 1, 0, 1 };
                diag_error(diags_out, 76, sp, src_view, "gagal menulis assembly: %s", opts->out_path);
                goto win_cleanup;
            }
        } else if (asm_buf.data) {
            fwrite(asm_buf.data, 1, asm_buf.len, stdout);
        }
        ok = true;
        goto win_cleanup;
    }

#ifdef _WIN32
    StrBuf asm_path, obj_path, cmd, libs;
    strbuf_init(&asm_path); strbuf_init(&obj_path); strbuf_init(&cmd); strbuf_init(&libs);
    if (out_exe_override) {
        strbuf_clear(out_exe_path);
        strbuf_push_cstr(out_exe_path, out_exe_override);
    } else if (opts->out_path) {
        strbuf_clear(out_exe_path);
        strbuf_push_cstr(out_exe_path, opts->out_path);
    } else {
        derive_path(input_path, is_linux ? ".elf" : ".exe", out_exe_path);
    }
    derive_path(out_exe_path->data, is_linux && dialect == ASM_DIALECT_GAS ? ".s" : ".asm", &asm_path);
    derive_path(out_exe_path->data, is_linux ? ".o" : ".obj", &obj_path);

    if (!write_entire_file(asm_path.data, asm_buf.data ? asm_buf.data : "", asm_buf.len)) {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        diag_error(diags_out, 76, sp, src_view, "gagal menulis %s", asm_path.data);
        goto build_cleanup;
    }

    if (is_linux) {
        if (!have_zig) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 73, sp, src_view, "zig.exe tidak ditemukan untuk cross-compile ELF64 %s",
                       is_arm64 ? "linux-arm64" : "linux-x64");
            goto build_cleanup;
        }
        StrBuf pal_src, ui_x11_src;
        strbuf_init(&pal_src);
        strbuf_init(&ui_x11_src);
        bool have_pal = find_linux_pal_file(is_arm64 ? "cz_sys_arm64.S" : "cz_sys_linux.S", &pal_src);
        bool have_x11 = (ui_doc_ptr != NULL) && find_linux_pal_file("cz_ui_x11.c", &ui_x11_src);
        if (ui_doc_ptr != NULL && !have_x11) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 74, sp, src_view, "pal/linux/cz_ui_x11.c tidak ditemukan");
            strbuf_destroy(&pal_src); strbuf_destroy(&ui_x11_src);
            goto build_cleanup;
        }
        strbuf_push_fmt(&cmd,
                        "\"%s\" cc -target %s -O2 -fno-sanitize=undefined -fno-stack-protector -fno-builtin -nostdlib -static -Wl,-e,_start -o \"%s\" \"%s\"%s%s%s%s%s%s",
                        zig_path.data,
                        is_arm64 ? "aarch64-linux-musl" : "x86_64-linux-musl",
                        out_exe_path->data, asm_path.data,
                        have_pal ? " \"" : "",
                        have_pal ? pal_src.data : "",
                        have_pal ? "\"" : "",
                        have_x11 ? " \"" : "",
                        have_x11 ? ui_x11_src.data : "",
                        have_x11 ? "\"" : "");
        strbuf_destroy(&pal_src);
        strbuf_destroy(&ui_x11_src);
        if (run_process(cmd.data) != 0) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 75, sp, src_view, "gagal cross-compile ELF64: %s", out_exe_path->data);
            goto build_cleanup;
        }
#ifndef _WIN32
        chmod(out_exe_path->data, 0755);
#endif
        remove(asm_path.data);
        ok = true;
        goto build_cleanup;
    }
    if (dialect == ASM_DIALECT_NASM) {
        if (!have_nasm) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 73, sp, src_view, "nasm.exe tidak ditemukan");
            goto build_cleanup;
        }
        strbuf_push_fmt(&cmd, "\"%s\" -f win64 -o \"%s\" \"%s\"", nasm_path.data, obj_path.data, asm_path.data);
    } else {
        if (!have_ml64) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 73, sp, src_view, "ml64.exe tidak ditemukan");
            goto build_cleanup;
        }
        strbuf_push_fmt(&cmd, "\"%s\" /nologo /c /Fo\"%s\" \"%s\"", ml64_path.data, obj_path.data, asm_path.data);
    }
    if (run_process(cmd.data) != 0) {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        diag_error(diags_out, 75, sp, src_view, "gagal merakit %s", asm_path.data);
        goto build_cleanup;
    }
    if (!locate_msvc_tool("link.exe", &link_path) || !locate_winsdk_um_x64(&lib_dir)) {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        diag_error(diags_out, 74, sp, src_view, "MSVC link.exe / WinSDK tidak ditemukan");
        goto build_cleanup;
    }
    for (uint32_t i = 0; i < ir.extern_count; i++) {
        append_unique_lib(&libs, ir.externs[i].lib_name);
    }
    StrBuf ui_obj;
    strbuf_init(&ui_obj);
    if (ui_doc_ptr != NULL) {
        if (!find_ui_pal_obj(&ui_obj)) {
            SourceSpan sp = { file_view, 1, 1, 0, 1 };
            diag_error(diags_out, 74, sp, src_view, "cz_ui_win.obj tidak ditemukan (jalankan build.ps1)");
            strbuf_destroy(&ui_obj);
            goto build_cleanup;
        }
        append_unique_lib(&libs, str_from_cstr("user32.lib"));
        append_unique_lib(&libs, str_from_cstr("gdi32.lib"));
    }

    SubsystemKind effective_subsys = opts->mode_explicit
        ? opts->subsystem
        : (ui_doc_ptr ? SUBSYSTEM_WINDOWS : SUBSYSTEM_CONSOLE);
    const char *subsys = (effective_subsys == SUBSYSTEM_WINDOWS) ? "WINDOWS" : "CONSOLE";
    strbuf_clear(&cmd);
    strbuf_push_fmt(&cmd,
                    "\"%s\" /NOLOGO /ENTRY:_start /SUBSYSTEM:%s /NODEFAULTLIB "
                    "/LIBPATH:\"%s\" /OUT:\"%s\" \"%s\"%s%s%s%s",
                    link_path.data, subsys, lib_dir.data, out_exe_path->data,
                    obj_path.data,
                    (ui_doc_ptr ? " \"" : ""),
                    (ui_doc_ptr ? ui_obj.data : ""),
                    (ui_doc_ptr ? "\"" : ""),
                    libs.data ? libs.data : "");
    strbuf_destroy(&ui_obj);
    if (run_process(cmd.data) != 0) {
        SourceSpan sp = { file_view, 1, 1, 0, 1 };
        diag_error(diags_out, 75, sp, src_view, "gagal linking %s", out_exe_path->data);
        goto build_cleanup;
    }
    remove(asm_path.data);
    remove(obj_path.data);
    ok = true;

build_cleanup:
    strbuf_destroy(&asm_path); strbuf_destroy(&obj_path);
    strbuf_destroy(&cmd); strbuf_destroy(&libs);
#endif

win_cleanup:
#ifdef _WIN32
    strbuf_destroy(&nasm_path); strbuf_destroy(&ml64_path); strbuf_destroy(&zig_path);
    strbuf_destroy(&link_path); strbuf_destroy(&lib_dir);
#endif
cleanup:
    strbuf_destroy(&asm_buf);
    ir_module_destroy(&ir);
    sema_result_destroy(&sema);
    free(all_decls.items);
    lm_destroy(&loaded);
    arena_destroy(&arena);
    return ok;
}

static void trim_crlf_end(StrBuf *sb) {
    while (sb->len > 0 && (sb->data[sb->len - 1u] == '\n' || sb->data[sb->len - 1u] == '\r')) {
        sb->data[--sb->len] = '\0';
    }
}

static void normalize_lf(const char *src, size_t len, StrBuf *out) {
    strbuf_clear(out);
    for (size_t i = 0; i < len; i++) {
        if (src[i] != '\r') strbuf_push_char(out, src[i]);
    }
    trim_crlf_end(out);
}

static int run_golden_tests(const BuildOptions *base_opts) {
#ifndef _WIN32
    const char *dir = base_opts->input_path ? base_opts->input_path : "tests/golden";
    DIR *dp = opendir(dir);
    if (!dp) {
        fprintf(stderr, "error[CZ070]: direktori golden test tidak ditemukan atau kosong: %s\n", dir);
        return 1;
    }
    int pass = 0, fail = 0;
    StrBuf junit, json;
    strbuf_init(&junit); strbuf_init(&json);
    bool first_json = true;
    BuildOptions bopts = *base_opts;
    bopts.cmd = CMD_BUILD;
    bopts.target = "linux-x64";
    bopts.asm_tool = ASM_TOOL_DIRECT;
    bopts.out_path = NULL;

    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (!has_ext(de->d_name, ".cz")) continue;
        if (base_opts->test_filter && base_opts->test_filter[0] != '\0' &&
            strstr(de->d_name, base_opts->test_filter) == NULL) continue;
        StrBuf cz_path, exp_path, err_path, tmp_bin;
        strbuf_init(&cz_path); strbuf_init(&exp_path); strbuf_init(&err_path); strbuf_init(&tmp_bin);
        strbuf_push_fmt(&cz_path, "%s/%s", dir, de->d_name);
        derive_path(cz_path.data, ".expected", &exp_path);
        derive_path(cz_path.data, ".err", &err_path);
        derive_path(cz_path.data, ".golden.elf", &tmp_bin);

        DiagList diags; diag_init(&diags);
        StrBuf built_bin; strbuf_init(&built_bin);
        bool case_ran = false, case_ok = false;

        if (file_exists(err_path.data)) {
            size_t elen = 0;
            char *eraw = read_entire_file(err_path.data, &elen);
            StrBuf want, got_fmt; strbuf_init(&want); strbuf_init(&got_fmt);
            if (eraw) normalize_lf(eraw, elen, &want);
            bool ok = compile_internal(&bopts, cz_path.data, tmp_bin.data, &diags, &built_bin);
            diag_format_all(&diags, &got_fmt);
            case_ran = true;
            if (!ok && want.data && got_fmt.data && strstr(got_fmt.data, want.data) != NULL) {
                printf("PASS [err] %s\n", de->d_name); pass++; case_ok = true;
            } else {
                printf("FAIL [err] %s (expected '%s')\n", de->d_name, want.data ? want.data : ""); fail++;
            }
            remove(tmp_bin.data);
            strbuf_destroy(&want); strbuf_destroy(&got_fmt); free(eraw);
        } else if (file_exists(exp_path.data)) {
            size_t elen = 0;
            char *eraw = read_entire_file(exp_path.data, &elen);
            int want_exit = 0;
            StrBuf want_out, got_raw, got_norm;
            strbuf_init(&want_out); strbuf_init(&got_raw); strbuf_init(&got_norm);
            if (eraw) {
                const char *body = eraw;
                if (strncmp(eraw, "exit=", 5) == 0) {
                    int parsed_exit = 0;
                    if (cz_parse_int_checked(eraw + 5, &parsed_exit)) want_exit = parsed_exit;
                    const char *nl = strchr(eraw, '\n');
                    body = nl ? (nl + 1) : "";
                }
                normalize_lf(body, strlen(body), &want_out);
            }
            case_ran = true;
            if (!compile_internal(&bopts, cz_path.data, tmp_bin.data, &diags, &built_bin)) {
                printf("FAIL [build] %s\n", de->d_name); print_diags(&diags); fail++;
            } else {
                chmod(built_bin.data, 0755);
                int rc = run_process_capture_posix(built_bin.data, &got_raw);
                normalize_lf(got_raw.data ? got_raw.data : "", got_raw.len, &got_norm);
                const char *wn = want_out.data ? want_out.data : "";
                const char *gn = got_norm.data ? got_norm.data : "";
                if (rc == want_exit && strcmp(wn, gn) == 0) {
                    printf("PASS [run] %s\n", de->d_name); pass++; case_ok = true;
                } else {
                    printf("FAIL [run] %s (exit got=%d want=%d; out got='%s' want='%s')\n",
                           de->d_name, rc, want_exit, gn, wn); fail++;
                }
            }
            remove(tmp_bin.data);
            strbuf_destroy(&want_out); strbuf_destroy(&got_raw); strbuf_destroy(&got_norm); free(eraw);
        }
        if (case_ran) {
            if (base_opts->test_junit_path) {
                strbuf_push_fmt(&junit, "  <testcase name=\"%s\">%s</testcase>\n",
                                de->d_name, case_ok ? "" : "<failure message=\"failed\"/>");
            }
            if (base_opts->test_json_path) {
                if (!first_json) strbuf_push_char(&json, ',');
                first_json = false;
                strbuf_push_fmt(&json, "{\"name\":\"%s\",\"ok\":%s}", de->d_name, case_ok ? "true" : "false");
            }
        }

        strbuf_destroy(&built_bin); diag_destroy(&diags);
        strbuf_destroy(&cz_path); strbuf_destroy(&exp_path); strbuf_destroy(&err_path); strbuf_destroy(&tmp_bin);
    }
    closedir(dp);
    if (base_opts->test_junit_path) {
        StrBuf full; strbuf_init(&full);
        strbuf_push_fmt(&full, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuite name=\"cz-golden\" tests=\"%d\" failures=\"%d\">\n%s</testsuite>\n",
                        pass + fail, fail, junit.data ? junit.data : "");
        (void)write_entire_file(base_opts->test_junit_path, full.data, full.len);
        strbuf_destroy(&full);
    }
    if (base_opts->test_json_path) {
        StrBuf full; strbuf_init(&full);
        strbuf_push_fmt(&full, "{\"passed\":%d,\"failed\":%d,\"cases\":[%s]}\n",
                        pass, fail, json.data ? json.data : "");
        (void)write_entire_file(base_opts->test_json_path, full.data, full.len);
        strbuf_destroy(&full);
    }
    strbuf_destroy(&junit); strbuf_destroy(&json);
    printf("golden tests: %d passed, %d failed\n", pass, fail);
    return (fail == 0 && pass > 0) ? 0 : 1;
#else
    const char *dir = base_opts->input_path ? base_opts->input_path : "tests/golden";
    StrBuf pattern;
    strbuf_init(&pattern);
    strbuf_push_fmt(&pattern, "%s\\*.cz", dir);

    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern.data, &fd);
    strbuf_destroy(&pattern);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "error[CZ070]: direktori golden test tidak ditemukan atau kosong: %s\n", dir);
        return 1;
    }

    int pass = 0, fail = 0;
    StrBuf junit, json;
    strbuf_init(&junit); strbuf_init(&json);
    bool first_json = true;
    BuildOptions bopts = *base_opts;
    bopts.cmd = CMD_BUILD;
    bopts.out_path = NULL;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (base_opts->test_filter && base_opts->test_filter[0] != '\0' &&
            strstr(fd.cFileName, base_opts->test_filter) == NULL) continue;
        StrBuf cz_path, exp_path, err_path, tmp_exe;
        strbuf_init(&cz_path); strbuf_init(&exp_path); strbuf_init(&err_path); strbuf_init(&tmp_exe);
        strbuf_push_fmt(&cz_path, "%s\\%s", dir, fd.cFileName);
        derive_path(cz_path.data, ".expected", &exp_path);
        derive_path(cz_path.data, ".err", &err_path);
        derive_path(cz_path.data, ".golden.exe", &tmp_exe);

        DiagList diags;
        diag_init(&diags);
        StrBuf built_exe;
        strbuf_init(&built_exe);
        bool case_ran = false, case_ok = false;

        if (file_exists(err_path.data)) {
            size_t elen = 0;
            char *eraw = read_entire_file(err_path.data, &elen);
            StrBuf want, got_fmt;
            strbuf_init(&want); strbuf_init(&got_fmt);
            if (eraw) normalize_lf(eraw, elen, &want);
            bool ok = compile_internal(&bopts, cz_path.data, tmp_exe.data, &diags, &built_exe);
            diag_format_all(&diags, &got_fmt);
            case_ran = true;
            if (!ok && want.data && got_fmt.data && strstr(got_fmt.data, want.data) != NULL) {
                printf("PASS [err] %s\n", fd.cFileName);
                pass++; case_ok = true;
            } else {
                printf("FAIL [err] %s (expected '%s')\n", fd.cFileName, want.data ? want.data : "");
                fail++;
            }
            remove(tmp_exe.data);
            { StrBuf mp; strbuf_init(&mp); strbuf_push_fmt(&mp, "%s.cz.map", tmp_exe.data); remove(mp.data); strbuf_destroy(&mp); }
            strbuf_destroy(&want); strbuf_destroy(&got_fmt); free(eraw);
        } else if (file_exists(exp_path.data)) {
            size_t elen = 0;
            char *eraw = read_entire_file(exp_path.data, &elen);
            int want_exit = 0;
            StrBuf want_out, got_raw, got_norm;
            strbuf_init(&want_out); strbuf_init(&got_raw); strbuf_init(&got_norm);
            if (eraw) {
                const char *body = eraw;
                if (strncmp(eraw, "exit=", 5) == 0) {
                    int parsed_exit = 0;
                    if (cz_parse_int_checked(eraw + 5, &parsed_exit)) want_exit = parsed_exit;
                    const char *nl = strchr(eraw, '\n');
                    body = nl ? (nl + 1) : "";
                }
                normalize_lf(body, strlen(body), &want_out);
            }
            case_ran = true;
            if (!compile_internal(&bopts, cz_path.data, tmp_exe.data, &diags, &built_exe)) {
                printf("FAIL [build] %s\n", fd.cFileName);
                print_diags(&diags);
                fail++;
            } else {
                StrBuf run_cmd;
                strbuf_init(&run_cmd);
                strbuf_push_fmt(&run_cmd, "\"%s\"", built_exe.data);
                int rc = run_process_capture(run_cmd.data, &got_raw);
                strbuf_destroy(&run_cmd);
                normalize_lf(got_raw.data ? got_raw.data : "", got_raw.len, &got_norm);
                const char *wn = want_out.data ? want_out.data : "";
                const char *gn = got_norm.data ? got_norm.data : "";
                if (rc == want_exit && strcmp(wn, gn) == 0) {
                    printf("PASS [run] %s\n", fd.cFileName);
                    pass++; case_ok = true;
                } else {
                    printf("FAIL [run] %s (exit got=%d want=%d; out got='%s' want='%s')\n",
                           fd.cFileName, rc, want_exit, gn, wn);
                    fail++;
                }
            }
            remove(tmp_exe.data);
            { StrBuf mp; strbuf_init(&mp); strbuf_push_fmt(&mp, "%s.cz.map", tmp_exe.data); remove(mp.data); strbuf_destroy(&mp); }
            strbuf_destroy(&want_out); strbuf_destroy(&got_raw); strbuf_destroy(&got_norm); free(eraw);
        }
        if (case_ran) {
            if (base_opts->test_junit_path) {
                strbuf_push_fmt(&junit, "  <testcase name=\"%s\">%s</testcase>\n",
                                fd.cFileName, case_ok ? "" : "<failure message=\"failed\"/>");
            }
            if (base_opts->test_json_path) {
                if (!first_json) strbuf_push_char(&json, ',');
                first_json = false;
                strbuf_push_fmt(&json, "{\"name\":\"%s\",\"ok\":%s}", fd.cFileName, case_ok ? "true" : "false");
            }
        }

        strbuf_destroy(&built_exe);
        diag_destroy(&diags);
        strbuf_destroy(&cz_path); strbuf_destroy(&exp_path); strbuf_destroy(&err_path); strbuf_destroy(&tmp_exe);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (base_opts->test_junit_path) {
        StrBuf full; strbuf_init(&full);
        strbuf_push_fmt(&full, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<testsuite name=\"cz-golden\" tests=\"%d\" failures=\"%d\">\n%s</testsuite>\n",
                        pass + fail, fail, junit.data ? junit.data : "");
        (void)write_entire_file(base_opts->test_junit_path, full.data, full.len);
        strbuf_destroy(&full);
    }
    if (base_opts->test_json_path) {
        StrBuf full; strbuf_init(&full);
        strbuf_push_fmt(&full, "{\"passed\":%d,\"failed\":%d,\"cases\":[%s]}\n",
                        pass, fail, json.data ? json.data : "");
        (void)write_entire_file(base_opts->test_json_path, full.data, full.len);
        strbuf_destroy(&full);
    }
    strbuf_destroy(&junit); strbuf_destroy(&json);

    printf("golden tests: %d passed, %d failed\n", pass, fail);
    return (fail == 0 && pass > 0) ? 0 : 1;
#endif
}

static void strip_ws_inplace(char **s, size_t *len) {
    while (*len > 0 && ((*s)[0] == ' ' || (*s)[0] == '\t' || (*s)[0] == '\r' || (*s)[0] == '\n')) {
        (*s)++; (*len)--;
    }
    while (*len > 0 && ((*s)[*len - 1u] == ' ' || (*s)[*len - 1u] == '\t' || (*s)[*len - 1u] == '\r' || (*s)[*len - 1u] == '\n')) {
        (*len)--;
    }
}

static void unquote_toml(char *s, size_t len, StrBuf *out) {
    strip_ws_inplace(&s, &len);
    if (len >= 2u && ((s[0] == '"' && s[len - 1u] == '"') || (s[0] == '\'' && s[len - 1u] == '\''))) {
        s++; len -= 2u;
    }
    strbuf_clear(out);
    strbuf_push_bytes(out, s, len);
}

static bool load_manifest_opts(
    const char *manifest_path,
    BuildOptions *eff,
    StrBuf *entry_buf,
    StrBuf *target_buf,
    StrBuf *out_buf,
    StrBuf *name_buf,
    StrBuf *ver_buf,
    StrBuf *comp_buf,
    StrBuf *icon_buf
) {
    size_t len = 0;
    char *raw = read_entire_file(manifest_path, &len);
    if (!raw) return false;

    StrBuf dir, val;
    strbuf_init(&dir); strbuf_init(&val);
    get_dir_of(manifest_path, &dir);

    char *p = raw;
    char *end = raw + len;
    while (p < end) {
        char *nl = p;
        while (nl < end && *nl != '\n') nl++;
        char *line = p;
        size_t llen = (size_t)(nl - p);
        p = (nl < end) ? (nl + 1) : end;

        /* Strip trailing inline comments outside quotes (simple best-effort). */
        bool in_q = false;
        for (size_t i = 0; i < llen; i++) {
            if (line[i] == '"') in_q = !in_q;
            else if (line[i] == '#' && !in_q) { llen = i; break; }
        }
        strip_ws_inplace(&line, &llen);
        if (llen == 0 || line[0] == '[') continue;

        char *eq = (char *)memchr(line, '=', llen);
        if (!eq) continue;
        char *k = line;
        size_t klen = (size_t)(eq - line);
        strip_ws_inplace(&k, &klen);
        char *v = eq + 1;
        size_t vlen = llen - (size_t)(v - line);
        unquote_toml(v, vlen, &val);
        if (!val.data) continue;

        if (klen == 5u && strncmp(k, "entry", 5) == 0) {
            strbuf_clear(entry_buf);
            if (strcmp(dir.data, ".") == 0 || strchr(val.data, ':') != NULL || val.data[0] == '/' || val.data[0] == '\\') {
                strbuf_push_view(entry_buf, strbuf_view(&val));
            } else {
                strbuf_push_fmt(entry_buf, "%s/%s", dir.data, val.data);
            }
            eff->input_path = entry_buf->data;
        } else if (klen == 6u && strncmp(k, "target", 6) == 0 && !eff->target_explicit) {
            strbuf_clear(target_buf);
            strbuf_push_view(target_buf, strbuf_view(&val));
            eff->target = target_buf->data;
        } else if (klen == 4u && strncmp(k, "mode", 4) == 0 && !eff->mode_explicit) {
            if (strcmp(val.data, "gui") == 0) { eff->subsystem = SUBSYSTEM_WINDOWS; eff->mode_explicit = true; }
            else if (strcmp(val.data, "cli") == 0) { eff->subsystem = SUBSYSTEM_CONSOLE; eff->mode_explicit = true; }
        } else if (klen == 3u && strncmp(k, "opt", 3) == 0 && !eff->opt_explicit) {
            int parsed_opt = 0;
            eff->opt_level = (cz_parse_int_checked(val.data, &parsed_opt) && parsed_opt > 0) ? 1 : 0;
        } else if (klen == 3u && strncmp(k, "out", 3) == 0 && !eff->out_path) {
            strbuf_clear(out_buf);
            if (strcmp(dir.data, ".") == 0 || strchr(val.data, ':') != NULL || val.data[0] == '/' || val.data[0] == '\\') {
                strbuf_push_view(out_buf, strbuf_view(&val));
            } else {
                strbuf_push_fmt(out_buf, "%s/%s", dir.data, val.data);
            }
            eff->out_path = out_buf->data;
        } else if (klen == 4u && strncmp(k, "name", 4) == 0 && !eff->app_name) {
            strbuf_clear(name_buf); strbuf_push_view(name_buf, strbuf_view(&val));
            eff->app_name = name_buf->data;
        } else if (klen == 7u && strncmp(k, "version", 7) == 0 && !eff->app_version) {
            strbuf_clear(ver_buf); strbuf_push_view(ver_buf, strbuf_view(&val));
            eff->app_version = ver_buf->data;
        } else if (klen == 7u && strncmp(k, "company", 7) == 0 && !eff->app_company) {
            strbuf_clear(comp_buf); strbuf_push_view(comp_buf, strbuf_view(&val));
            eff->app_company = comp_buf->data;
        } else if (klen == 4u && strncmp(k, "icon", 4) == 0 && !eff->icon_path) {
            strbuf_clear(icon_buf);
            if (strcmp(dir.data, ".") == 0 || strchr(val.data, ':') != NULL || val.data[0] == '/' || val.data[0] == '\\') {
                strbuf_push_view(icon_buf, strbuf_view(&val));
            } else {
                strbuf_push_fmt(icon_buf, "%s/%s", dir.data, val.data);
            }
            eff->icon_path = icon_buf->data;
        } else if (klen == 4u && strncmp(k, "rsrc", 4) == 0 && !eff->rsrc_explicit) {
            if (strcmp(val.data, "false") == 0 || strcmp(val.data, "0") == 0) eff->no_rsrc = true;
            else if (strcmp(val.data, "true") == 0 || strcmp(val.data, "1") == 0) eff->no_rsrc = false;
        }
    }

    strbuf_destroy(&dir); strbuf_destroy(&val);
    free(raw);
    return eff->input_path != NULL;
}

static int run_init_project(const BuildOptions *opts) {
    const char *dir = opts->input_path ? opts->input_path : ".";
#ifdef _WIN32
    if (strcmp(dir, ".") != 0) {
        if (!CreateDirectoryA(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
            fprintf(stderr, "error[CZ076]: gagal membuat direktori proyek: %s\n", dir);
            return 1;
        }
    }
#endif
    StrBuf toml_path, main_path, toml_body;
    strbuf_init(&toml_path); strbuf_init(&main_path); strbuf_init(&toml_body);
    if (strcmp(dir, ".") == 0) {
        strbuf_push_cstr(&toml_path, "cz.toml");
        strbuf_push_cstr(&main_path, "main.cz");
    } else {
        strbuf_push_fmt(&toml_path, "%s/cz.toml", dir);
        strbuf_push_fmt(&main_path, "%s/main.cz", dir);
    }

#ifdef _WIN32
    if (file_exists(toml_path.data) || file_exists(main_path.data)) {
        fprintf(stderr, "error[CZ076]: proyek sudah memiliki cz.toml atau main.cz di: %s\n", dir);
        strbuf_destroy(&toml_path); strbuf_destroy(&main_path); strbuf_destroy(&toml_body);
        return 1;
    }
#endif

    const char *slash1 = strrchr(dir, '/');
    const char *slash2 = strrchr(dir, '\\');
    const char *base = slash1 > slash2 ? slash1 + 1 : (slash2 ? slash2 + 1 : dir);
    const char *proj_name = (strcmp(base, ".") == 0 || base[0] == '\0') ? "cz_app" : base;

    strbuf_push_fmt(&toml_body,
                    "[project]\n"
                    "name = \"%s\"\n"
                    "version = \"0.1.0\"\n"
                    "entry = \"main.cz\"\n"
                    "target = \"win-x64\"\n"
                    "mode = \"cli\"\n"
                    "opt = 1\n",
                    proj_name);
    const char *main_body =
        "use std.sys\n\n"
        "fn main() -> i32 {\n"
        "    sys.println(\"Halo dari proyek Cz-lang!\")\n"
        "    return 0\n"
        "}\n";

    bool ok1 = write_entire_file(toml_path.data, toml_body.data, toml_body.len);
    bool ok2 = write_entire_file(main_path.data, main_body, strlen(main_body));
    strbuf_destroy(&toml_path); strbuf_destroy(&main_path); strbuf_destroy(&toml_body);
    if (!ok1 || !ok2) {
        fprintf(stderr, "error[CZ076]: gagal menulis file proyek di: %s\n", dir);
        return 1;
    }
    printf("Proyek Cz-lang dibuat di '%s' (cz.toml, main.cz). Jalankan: cz run\n", dir);
    return 0;
}

int driver_execute(const BuildOptions *opts) {
    if (opts->cmd == CMD_TEST) {
        return run_golden_tests(opts);
    }
    if (opts->cmd == CMD_INIT) {
        return run_init_project(opts);
    }

    BuildOptions eff = *opts;
    StrBuf m_entry, m_target, m_out, m_name, m_ver, m_comp, m_icon;
    strbuf_init(&m_entry); strbuf_init(&m_target); strbuf_init(&m_out);
    strbuf_init(&m_name); strbuf_init(&m_ver); strbuf_init(&m_comp); strbuf_init(&m_icon);

    const char *manifest_path = NULL;
    if (!eff.input_path) {
#ifdef _WIN32
        if (file_exists("cz.toml")) manifest_path = "cz.toml";
#else
        manifest_path = "cz.toml";
#endif
    } else if (has_ext(eff.input_path, "cz.toml")) {
        manifest_path = eff.input_path;
    }

    if (manifest_path) {
        if (!load_manifest_opts(manifest_path, &eff, &m_entry, &m_target, &m_out, &m_name, &m_ver, &m_comp, &m_icon)) {
            fprintf(stderr, "error[CZ070]: gagal membaca manifest proyek atau field 'entry' kosong: %s\n", manifest_path);
            strbuf_destroy(&m_entry); strbuf_destroy(&m_target); strbuf_destroy(&m_out);
            strbuf_destroy(&m_name); strbuf_destroy(&m_ver); strbuf_destroy(&m_comp); strbuf_destroy(&m_icon);
            return 1;
        }
    }

    if (!eff.input_path) {
        fprintf(stderr, "error[CZ072]: path file sumber belum diberikan (dan cz.toml tidak ditemukan)\n");
        strbuf_destroy(&m_entry); strbuf_destroy(&m_target); strbuf_destroy(&m_out);
        strbuf_destroy(&m_name); strbuf_destroy(&m_ver); strbuf_destroy(&m_comp); strbuf_destroy(&m_icon);
        return 1;
    }
    if (!has_ext(eff.input_path, ".cz") && !has_ext(eff.input_path, ".czi")) {
        fprintf(stderr, "error[CZ071]: ekstensi file tidak valid (hanya *.cz dan *.czi): %s\n", eff.input_path);
        strbuf_destroy(&m_entry); strbuf_destroy(&m_target); strbuf_destroy(&m_out);
        strbuf_destroy(&m_name); strbuf_destroy(&m_ver); strbuf_destroy(&m_comp); strbuf_destroy(&m_icon);
        return 1;
    }

    bool ok = false;
    if (eff.cmd == CMD_PREVIEW) {
        int prc = driver_preview(&eff, eff.input_path);
        strbuf_destroy(&m_entry); strbuf_destroy(&m_target); strbuf_destroy(&m_out);
        strbuf_destroy(&m_name); strbuf_destroy(&m_ver); strbuf_destroy(&m_comp); strbuf_destroy(&m_icon);
        return prc;
    }
    if (eff.cmd == CMD_DESIGN) {
        int drc = driver_design(&eff, eff.input_path);
        strbuf_destroy(&m_entry); strbuf_destroy(&m_target); strbuf_destroy(&m_out);
        strbuf_destroy(&m_name); strbuf_destroy(&m_ver); strbuf_destroy(&m_comp); strbuf_destroy(&m_icon);
        return drc;
    }

    DiagList diags;
    diag_init(&diags);
    StrBuf out_exe;
    strbuf_init(&out_exe);

    ok = compile_internal(&eff, eff.input_path, NULL, &diags, &out_exe);
    print_diags(&diags);
    int rc = ok ? 0 : 1;

    if (ok && eff.cmd == CMD_RUN && out_exe.data) {
#ifdef _WIN32
        StrBuf run_cmd;
        strbuf_init(&run_cmd);
        strbuf_push_fmt(&run_cmd, "\"%s\"", out_exe.data);
        rc = run_process(run_cmd.data);
        strbuf_destroy(&run_cmd);
#else
        StrBuf run_out;
        strbuf_init(&run_out);
        rc = run_process_capture_posix(out_exe.data, &run_out);
        if (run_out.data && run_out.len > 0) (void)fwrite(run_out.data, 1, run_out.len, stdout);
        strbuf_destroy(&run_out);
#endif
    }

    strbuf_destroy(&out_exe);
    diag_destroy(&diags);
    strbuf_destroy(&m_entry); strbuf_destroy(&m_target); strbuf_destroy(&m_out);
    strbuf_destroy(&m_name); strbuf_destroy(&m_ver); strbuf_destroy(&m_comp); strbuf_destroy(&m_icon);
    return rc;
}
