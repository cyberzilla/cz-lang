#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "preview.h"

#include "../common/arena.h"
#include "../common/diag.h"
#include "../common/limits.h"
#include "../common/str.h"
#include "../common/ui_theme.h"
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
#include "embedded_std.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../../pal/win/ui_gdip_win.h"

static CzGdipApi g_pv_gdip;

#define PV_NODE_COLUMN   1
#define PV_NODE_ROW      2
#define PV_NODE_LABEL    3
#define PV_NODE_BUTTON   4
#define PV_NODE_INPUT    5
#define PV_NODE_CHECKBOX 6
#define PV_NODE_PROGRESS 7
#define PV_NODE_SLIDER   8
#define PV_NODE_TEXTAREA 9
#define PV_NODE_TAB      10
#define PV_NODE_LIST     11
#define PV_NODE_TABLE    12

#define PV_TEXT_CAP      CZ_UI_TEXT_CAP
#define PV_TIMER_ID      1
#define PV_POLL_MS       250
#define PV_MAX_CALLS     256
#define PV_FFI_MAX_ARGS  16u

typedef struct CzFfiCall {
    void *proc;
    uint64_t args[PV_FFI_MAX_ARGS];
    uint64_t ret_gpr;
    uint64_t ret_xmm;
} CzFfiCall;

_Static_assert(offsetof(CzFfiCall, proc) == 0u, "CzFfiCall.proc offset mismatch");
_Static_assert(offsetof(CzFfiCall, args) == 8u, "CzFfiCall.args offset mismatch");
_Static_assert(offsetof(CzFfiCall, ret_gpr) == 136u, "CzFfiCall.ret_gpr offset mismatch");
_Static_assert(offsetof(CzFfiCall, ret_xmm) == 144u, "CzFfiCall.ret_xmm offset mismatch");

typedef void (*CzFfiTrampFn)(CzFfiCall *call);

typedef uint64_t (*CzFfiFn12)(
    uint64_t, uint64_t, uint64_t, uint64_t,
    uint64_t, uint64_t, uint64_t, uint64_t,
    uint64_t, uint64_t, uint64_t, uint64_t
);

typedef struct PvNode {
    int32_t kind;
    int32_t parent_idx;
    int32_t widget_id;
    int32_t padding;
    int32_t gap;
    int32_t font_size;
    int32_t font_bold;
    int32_t checked;
    int32_t value;
    uint32_t color_rgb;
    int32_t event_fn_idx;
    char id_name[64];
    char text[PV_TEXT_CAP];
    RECT rect;
} PvNode;

typedef struct PvLoadedFile {
    char *path;
    char *src;
    FILETIME mtime;
} PvLoadedFile;

typedef struct PvDllEntry {
    char *lib_name;
    HMODULE mod;
} PvDllEntry;

typedef struct PvProcEntry {
    char *lib_name;
    char *sym_name;
    FARPROC proc;
} PvProcEntry;

typedef struct PvProgram {
    Arena arena;
    PvLoadedFile *files;
    size_t file_count;
    size_t file_cap;
    SemaResult sema;
    IrModule ir;
    CziDoc ui_doc;
    bool has_ui;
    char title[PV_TEXT_CAP];
    int32_t width;
    int32_t height;
    int32_t dark_theme;
    uint32_t win_flags;
    int32_t on_load_fn_idx;
    int32_t on_timer_fn_idx;
    int32_t tick_ms;
    PvNode *nodes;
    int32_t node_count;
    int32_t node_cap;
    /* Runtime state owned by VM */
    uint8_t *global_mem;
    size_t *global_offs;
    char *fmt_buf;
    size_t fmt_pos;
    size_t fmt_cap;
    /* Dynamic FFI caches */
    PvDllEntry *dlls;
    size_t dll_count;
    size_t dll_cap;
    PvProcEntry *procs;
    size_t proc_count;
    size_t proc_cap;
    bool exit_requested;
    int exit_code;
} PvProgram;

typedef struct PvCtx {
    const BuildOptions *opts;
    char input_path[MAX_PATH];
    PvProgram *prog;
    HWND hwnd;
    int32_t hover_idx;
    int32_t press_idx;
    int32_t focus_idx;
    int32_t drag_slider;
    int32_t tracking_mouse;
    bool has_error;
} PvCtx;

static PvCtx *g_pv;

static size_t pv_align_up(size_t val, size_t al) {
    if (al <= 1u) return val;
    return (val + (al - 1u)) & ~(al - 1u);
}

static void pv_copy_cstr(char *dst, size_t cap, const char *src, size_t len) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    if (len >= cap) len = cap - 1u;
    if (len > 0) memcpy(dst, src, len);
    dst[len] = '\0';
}

static int pv_utf8_to_wide(const char *utf8, wchar_t *out, int out_cap) {
    if (!utf8 || utf8[0] == '\0') { out[0] = 0; return 0; }
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, out_cap);
    if (n <= 0) { out[0] = 0; return 0; }
    return n - 1;
}

static bool pv_get_mtime(const char *path, FILETIME *out) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data)) return false;
    *out = data.ftLastWriteTime;
    return true;
}

static char *pv_read_file(const char *path, size_t *out_len) {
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

static bool pv_file_exists(const char *path) {
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static void pv_get_dir(const char *path, StrBuf *out) {
    strbuf_clear(out);
    const char *s1 = strrchr(path, '/');
    const char *s2 = strrchr(path, '\\');
    const char *last = s1 > s2 ? s1 : s2;
    if (!last) strbuf_push_char(out, '.');
    else       strbuf_push_bytes(out, path, (size_t)(last - path));
}

static bool pv_resolve_mod(const char *importer, StrView mod_path, StrBuf *out) {
    StrBuf rel, dir, cand;
    strbuf_init(&rel); strbuf_init(&dir); strbuf_init(&cand);
    for (size_t i = 0; i < mod_path.len; i++) {
        strbuf_push_char(&rel, mod_path.data[i] == '.' ? '/' : mod_path.data[i]);
    }
    strbuf_push_cstr(&rel, ".cz");
    pv_get_dir(importer, &dir);
    strbuf_push_fmt(&cand, "%s/%s", dir.data, rel.data);
    if (pv_file_exists(cand.data)) { strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand)); goto found; }
    if (pv_file_exists(rel.data))  { strbuf_clear(out); strbuf_push_view(out, strbuf_view(&rel));  goto found; }
    char exe_buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe_buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        StrBuf ed;
        strbuf_init(&ed);
        pv_get_dir(exe_buf, &ed);
        strbuf_clear(&cand);
        strbuf_push_fmt(&cand, "%s/%s", ed.data, rel.data);
        if (pv_file_exists(cand.data)) {
            strbuf_destroy(&ed);
            strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand));
            goto found;
        }
        strbuf_clear(&cand);
        strbuf_push_fmt(&cand, "%s/../%s", ed.data, rel.data);
        strbuf_destroy(&ed);
        if (pv_file_exists(cand.data)) {
            strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand));
            goto found;
        }
    }
    strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand);
    {
        const EmbeddedStdMod *emb = embedded_std_find(mod_path.data, mod_path.len);
        if (emb) { strbuf_clear(out); strbuf_push_cstr(out, emb->virt_path); return true; }
    }
    return false;
found:
    strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand);
    return true;
}

static bool pv_has_file(const PvProgram *p, const char *path) {
    for (size_t i = 0; i < p->file_count; i++) {
        if (strcmp(p->files[i].path, path) == 0) return true;
    }
    return false;
}

static bool pv_add_file(PvProgram *p, const char *path, char *src) {
    if (p->file_count == p->file_cap) {
        size_t nc = p->file_cap ? p->file_cap * 2u : 16u;
        PvLoadedFile *grown = (PvLoadedFile *)realloc(p->files, nc * sizeof(PvLoadedFile));
        if (!grown) return false;
        p->files = grown;
        p->file_cap = nc;
    }
    PvLoadedFile *lf = &p->files[p->file_count++];
    size_t plen = strlen(path);
    lf->path = (char *)malloc(plen + 1u);
    if (!lf->path) return false;
    memcpy(lf->path, path, plen + 1u);
    lf->src = src;
    memset(&lf->mtime, 0, sizeof(lf->mtime));
    pv_get_mtime(path, &lf->mtime);
    return true;
}

typedef struct PvDeclVec {
    Decl **items;
    size_t count;
    size_t cap;
} PvDeclVec;

static void pv_decl_push(PvDeclVec *dv, Decl *d) {
    if (dv->count == dv->cap) {
        size_t nc = dv->cap ? dv->cap * 2u : 32u;
        Decl **g = (Decl **)realloc(dv->items, nc * sizeof(Decl *));
        if (!g) return;
        dv->items = g;
        dv->cap = nc;
    }
    dv->items[dv->count++] = d;
}

static bool pv_load_cz(
    PvProgram *p,
    const char *path,
    DiagList *diags,
    PvDeclVec *all_decls,
    bool is_root
) {
    if (pv_has_file(p, path)) return true;
    size_t len = 0;
    char *raw = NULL;
    const EmbeddedStdMod *emb = embedded_std_find(path, strlen(path));
    if (emb) {
        raw = embedded_std_materialize(emb, &len);
    } else {
        raw = pv_read_file(path, &len);
    }
    if (!raw) {
        SourceSpan sp = { str_from_cstr(path), 1, 1, 0, 1 };
        diag_error(diags, 70, sp, str_view("", 0), "file sumber/modul tidak ditemukan: %s", path);
        return false;
    }
    if (!pv_add_file(p, path, raw)) { free(raw); return false; }

    StrView fv = str_from_cstr(p->files[p->file_count - 1u].path);
    StrView sv = str_view(raw, len);
    Lexer lex;
    TokenVec toks;
    Program prog;
    memset(&toks, 0, sizeof(toks));
    memset(&prog, 0, sizeof(prog));

    lexer_init(&lex, fv, sv, LEX_MODE_CZ, diags);
    if (!lexer_tokenize_all(&lex, &toks) || diag_has_errors(diags)) {
        token_vec_destroy(&toks);
        return false;
    }
    TargetInfo tinfo = { "windows", "x86_64" };
    bool ok = parse_program_for_target(&toks, sv, tinfo, &p->arena, diags, &prog);
    token_vec_destroy(&toks);
    if (!ok) return false;

    for (size_t i = 0; i < prog.decl_count; i++) {
        Decl *d = prog.decls[i];
        if (d->kind == DECL_USE && !d->as.use_decl.is_ui) {
            StrBuf mp;
            strbuf_init(&mp);
            if (!pv_resolve_mod(path, d->as.use_decl.mod_path, &mp)) {
                diag_error(diags, 70, d->span, sv, "modul '%.*s' tidak ditemukan",
                           (int)d->as.use_decl.mod_path.len, d->as.use_decl.mod_path.data);
                strbuf_destroy(&mp);
                return false;
            }
            bool mok = pv_load_cz(p, mp.data, diags, all_decls, false);
            strbuf_destroy(&mp);
            if (!mok) return false;
            pv_decl_push(all_decls, d);
        } else {
            if (!is_root && d->kind == DECL_FN && str_eq_cstr(d->name, "main")) continue;
            pv_decl_push(all_decls, d);
        }
    }
    return true;
}

static void pv_flatten_czi_node(PvProgram *p, const CziNode *cn, int32_t parent_idx) {
    if (p->node_count == p->node_cap) {
        int32_t nc = p->node_cap ? p->node_cap * 2 : 32;
        PvNode *grown = (PvNode *)realloc(p->nodes, (size_t)nc * sizeof(PvNode));
        if (!grown) return;
        p->nodes = grown;
        p->node_cap = nc;
    }
    int32_t idx = p->node_count++;
    PvNode *n = &p->nodes[idx];
    memset(n, 0, sizeof(*n));
    n->parent_idx = parent_idx;
    n->widget_id = cn->widget_id;
    n->color_rgb = 0xFFFFFFFFu;
    n->event_fn_idx = -1;

    if (str_eq_cstr(cn->kind, "column"))        n->kind = PV_NODE_COLUMN;
    else if (str_eq_cstr(cn->kind, "row"))      n->kind = PV_NODE_ROW;
    else if (str_eq_cstr(cn->kind, "label"))    n->kind = PV_NODE_LABEL;
    else if (str_eq_cstr(cn->kind, "button"))   n->kind = PV_NODE_BUTTON;
    else if (str_eq_cstr(cn->kind, "input"))    n->kind = PV_NODE_INPUT;
    else if (str_eq_cstr(cn->kind, "checkbox")) n->kind = PV_NODE_CHECKBOX;
    else if (str_eq_cstr(cn->kind, "progress")) n->kind = PV_NODE_PROGRESS;
    else if (str_eq_cstr(cn->kind, "slider"))   n->kind = PV_NODE_SLIDER;
    else if (str_eq_cstr(cn->kind, "textarea")) n->kind = PV_NODE_TEXTAREA;
    else if (str_eq_cstr(cn->kind, "tab"))      n->kind = PV_NODE_TAB;
    else if (str_eq_cstr(cn->kind, "list"))     n->kind = PV_NODE_LIST;
    else if (str_eq_cstr(cn->kind, "table"))    n->kind = PV_NODE_TABLE;
    else                                        n->kind = PV_NODE_COLUMN;

    if (cn->id.len > 0) pv_copy_cstr(n->id_name, sizeof(n->id_name), cn->id.data, cn->id.len);

    const CziProp *pr = NULL;
    if ((pr = czi_find_prop(cn->props, cn->prop_count, "padding")) != NULL) n->padding = (int32_t)pr->int_val;
    if ((pr = czi_find_prop(cn->props, cn->prop_count, "gap")) != NULL)     n->gap = (int32_t)pr->int_val;
    if ((pr = czi_find_prop(cn->props, cn->prop_count, "size")) != NULL)    n->font_size = (int32_t)pr->int_val;
    if ((pr = czi_find_prop(cn->props, cn->prop_count, "value")) != NULL)   n->value = (int32_t)pr->int_val;
    if ((pr = czi_find_prop(cn->props, cn->prop_count, "weight")) != NULL && str_eq_cstr(pr->str_val, "bold")) n->font_bold = 1;
    if ((pr = czi_find_prop(cn->props, cn->prop_count, "color")) != NULL)   n->color_rgb = pr->color_rgba & 0x00FFFFFFu;
    if ((pr = czi_find_prop(cn->props, cn->prop_count, "text")) != NULL)    pv_copy_cstr(n->text, sizeof(n->text), pr->str_val.data, pr->str_val.len);
    if ((pr = czi_find_prop(cn->props, cn->prop_count, "checked")) != NULL && pr->kind == CZI_VAL_BOOL && pr->bool_val) n->checked = 1;

    for (size_t i = 0; i < cn->child_count; i++) {
        pv_flatten_czi_node(p, cn->children[i], idx);
    }
}

static void pv_program_destroy(PvProgram *p) {
    if (!p) return;
    for (size_t i = 0; i < p->proc_count; i++) {
        free(p->procs[i].lib_name);
        free(p->procs[i].sym_name);
    }
    free(p->procs);
    for (size_t i = 0; i < p->dll_count; i++) {
        free(p->dlls[i].lib_name);
    }
    free(p->dlls);
    free(p->fmt_buf);
    free(p->nodes);
    free(p->global_mem);
    free(p->global_offs);
    ir_module_destroy(&p->ir);
    sema_result_destroy(&p->sema);
    for (size_t i = 0; i < p->file_count; i++) {
        free(p->files[i].path);
        free(p->files[i].src);
    }
    free(p->files);
    arena_destroy(&p->arena);
    free(p);
}

static char *pv_dup_view(StrView v) {
    char *s = (char *)malloc(v.len + 1u);
    if (!s) return NULL;
    if (v.len > 0) memcpy(s, v.data, v.len);
    s[v.len] = '\0';
    return s;
}

static FARPROC pv_resolve_extern(PvProgram *p, const IrExtern *ext) {
    for (size_t i = 0; i < p->proc_count; i++) {
        if (strlen(p->procs[i].sym_name) == ext->sym_name.len &&
            memcmp(p->procs[i].sym_name, ext->sym_name.data, ext->sym_name.len) == 0 &&
            strlen(p->procs[i].lib_name) == ext->lib_name.len &&
            memcmp(p->procs[i].lib_name, ext->lib_name.data, ext->lib_name.len) == 0) {
            return p->procs[i].proc;
        }
    }

    char *lib_c = pv_dup_view(ext->lib_name);
    char *sym_c = pv_dup_view(ext->sym_name);
    if (!lib_c || !sym_c) { free(lib_c); free(sym_c); return NULL; }

    HMODULE mod = NULL;
    for (size_t i = 0; i < p->dll_count; i++) {
        if (_stricmp(p->dlls[i].lib_name, lib_c) == 0) { mod = p->dlls[i].mod; break; }
    }
    if (!mod) {
        mod = LoadLibraryA(lib_c);
        if (p->dll_count == p->dll_cap) {
            size_t nc = p->dll_cap ? p->dll_cap * 2u : 8u;
            PvDllEntry *g = (PvDllEntry *)realloc(p->dlls, nc * sizeof(PvDllEntry));
            if (g) { p->dlls = g; p->dll_cap = nc; }
        }
        if (p->dll_count < p->dll_cap) {
            p->dlls[p->dll_count].lib_name = pv_dup_view(ext->lib_name);
            p->dlls[p->dll_count].mod = mod;
            p->dll_count++;
        }
    }
    FARPROC proc = mod ? GetProcAddress(mod, sym_c) : NULL;
    if (p->proc_count == p->proc_cap) {
        size_t nc = p->proc_cap ? p->proc_cap * 2u : 16u;
        PvProcEntry *g = (PvProcEntry *)realloc(p->procs, nc * sizeof(PvProcEntry));
        if (g) { p->procs = g; p->proc_cap = nc; }
    }
    if (p->proc_count < p->proc_cap) {
        p->procs[p->proc_count].lib_name = lib_c;
        p->procs[p->proc_count].sym_name = sym_c;
        p->procs[p->proc_count].proc = proc;
        p->proc_count++;
    } else {
        free(lib_c); free(sym_c);
    }
    return proc;
}

static PvProgram *pv_load_program(const char *input_path, int opt_level, DiagList *diags) {
    PvProgram *p = (PvProgram *)calloc(1, sizeof(PvProgram));
    if (!p) return NULL;
    arena_init(&p->arena, 64u * 1024u);
    p->on_load_fn_idx = -1;
    p->on_timer_fn_idx = -1;
    p->tick_ms = 250;
    p->width = 400;
    p->height = 260;
    p->dark_theme = 1;
    p->fmt_cap = 65536u;
    p->fmt_buf = (char *)malloc(p->fmt_cap);
    pv_copy_cstr(p->title, sizeof(p->title), "Cz-lang Preview", 15);

    PvDeclVec all_decls;
    memset(&all_decls, 0, sizeof(all_decls));
    StrView sv = str_view("", 0);
    const CziDoc *ui_ptr = NULL;

    if (str_ends_with(str_from_cstr(input_path), str_from_cstr(".czi"))) {
        size_t len = 0;
        char *raw = pv_read_file(input_path, &len);
        if (!raw) {
            SourceSpan sp = { str_from_cstr(input_path), 1, 1, 0, 1 };
            diag_error(diags, 70, sp, sv, "file *.czi tidak ditemukan: %s", input_path);
            goto fail;
        }
        pv_add_file(p, input_path, raw);
        sv = str_view(raw, len);
        if (!parse_czi(str_from_cstr(p->files[0].path), sv, &p->arena, diags, &p->ui_doc)) goto fail;
        ui_ptr = &p->ui_doc;
        p->has_ui = true;
    } else {
        if (!pv_load_cz(p, input_path, diags, &all_decls, true)) goto fail;
        sv = str_from_cstr(p->files[0].src);
        for (size_t i = 0; i < all_decls.count; i++) {
            const Decl *d = all_decls.items[i];
            if (d->kind != DECL_USE || !d->as.use_decl.is_ui) continue;
            StrBuf dir, cp;
            strbuf_init(&dir); strbuf_init(&cp);
            pv_get_dir(input_path, &dir);
            strbuf_push_fmt(&cp, "%s/%.*s", dir.data, (int)d->as.use_decl.ui_path.len, d->as.use_decl.ui_path.data);
            size_t clen = 0;
            char *craw = pv_read_file(cp.data, &clen);
            if (!craw) {
                diag_error(diags, 40, d->span, sv, "file *.czi tidak ditemukan: %s", cp.data);
                strbuf_destroy(&dir); strbuf_destroy(&cp);
                goto fail;
            }
            pv_add_file(p, cp.data, craw);
            bool cok = parse_czi(str_from_cstr(p->files[p->file_count - 1u].path), str_view(craw, clen), &p->arena, diags, &p->ui_doc);
            strbuf_destroy(&dir); strbuf_destroy(&cp);
            if (!cok) goto fail;
            ui_ptr = &p->ui_doc;
            p->has_ui = true;
            break;
        }
    }

    Program prog;
    memset(&prog, 0, sizeof(prog));
    prog.arena = &p->arena;
    prog.decl_count = all_decls.count;
    if (all_decls.count > 0) {
        prog.decls = (Decl **)arena_alloc(&p->arena, all_decls.count * sizeof(Decl *), 8u);
        memcpy(prog.decls, all_decls.items, all_decls.count * sizeof(Decl *));
    }
    if (!sema_analyze_with_ui(&prog, ui_ptr, sv, diags, &p->sema)) goto fail;
    if (!ir_generate_with_ui(&prog, &p->sema, ui_ptr, sv, diags, &p->ir)) goto fail;
    if (opt_level > 0) ir_optimize(&p->ir);

    if (!p->has_ui && p->ir.main_func_index < 0) {
        SourceSpan sp = { str_from_cstr(input_path), 1, 1, 0, 1 };
        diag_error(diags, 34, sp, sv, "cz preview membutuhkan *.czi, `use ui`, atau `fn main()`");
        goto fail;
    }

    if (p->ir.global_count > 0) {
        p->global_offs = (size_t *)calloc(p->ir.global_count, sizeof(size_t));
        size_t total = 0;
        for (uint32_t i = 0; i < p->ir.global_count; i++) {
            const Type *t = p->ir.globals[i].type;
            uint32_t sz = (t && t->size > 0) ? t->size : 8u;
            uint32_t al = (t && t->align > 0) ? (t->align > 8u ? 8u : t->align) : 8u;
            total = pv_align_up(total, al);
            p->global_offs[i] = total;
            total += sz;
        }
        p->global_mem = (uint8_t *)calloc(total ? total : 8u, 1u);
        for (uint32_t i = 0; i < p->ir.global_count; i++) {
            const IrGlobal *g = &p->ir.globals[i];
            if (g->type && !type_is_aggregate(g->type)) {
                size_t sz = (g->type->size > 0 && g->type->size <= 8u) ? g->type->size : 8u;
                memcpy(p->global_mem + p->global_offs[i], &g->init_u64, sz);
            }
        }
    }

    if (p->has_ui) {
        for (size_t i = 0; i < p->ui_doc.decl_count; i++) {
            const CziDecl *wd = p->ui_doc.decls[i];
            if (wd->is_component) continue;
            const CziProp *pr = NULL;
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "title")) != NULL) {
                pv_copy_cstr(p->title, sizeof(p->title), pr->str_val.data, pr->str_val.len);
            } else {
                pv_copy_cstr(p->title, sizeof(p->title), wd->name.data, wd->name.len);
            }
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "width")) != NULL && pr->int_val > 100)  p->width = (int32_t)pr->int_val;
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "height")) != NULL && pr->int_val > 80)  p->height = (int32_t)pr->int_val;
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "tick")) != NULL && pr->int_val >= 16)   p->tick_ms = (int32_t)pr->int_val;
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "theme")) != NULL && str_eq_cstr(pr->str_val, "light")) p->dark_theme = 0;
            {
                unsigned int wf = CZ_WF_DEFAULT;
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "style")) != NULL && (pr->kind == CZI_VAL_STRING || pr->kind == CZI_VAL_IDENT)) {
                    wf = cz_win_flags_from_style(cz_win_style_from_str(pr->str_val.data, pr->str_val.len));
                }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "resize")) != NULL && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_RESIZE; else wf &= ~CZ_WF_RESIZE; }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "minimize")) != NULL && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_MINIMIZE; else wf &= ~CZ_WF_MINIMIZE; }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "maximize")) != NULL && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_MAXIMIZE; else wf &= ~CZ_WF_MAXIMIZE; }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "close")) != NULL && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_CLOSE; else wf &= ~CZ_WF_CLOSE; }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "topmost")) != NULL && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_TOPMOST; else wf &= ~CZ_WF_TOPMOST; }
                p->win_flags = wf;
            }
            for (size_t c = 0; c < wd->child_count; c++) {
                pv_flatten_czi_node(p, wd->children[c], -1);
            }
            break;
        }

        for (uint32_t f = 0; f < p->ir.func_count; f++) {
            const IrFunc *fn = &p->ir.funcs[f];
            if (!fn->is_event) continue;
            if (fn->event_widget_id == -1) {
                p->on_load_fn_idx = (int32_t)f;
            } else if (fn->event_widget_id == -2) {
                p->on_timer_fn_idx = (int32_t)f;
            } else {
                for (int32_t n = 0; n < p->node_count; n++) {
                    if (p->nodes[n].widget_id == fn->event_widget_id) {
                        p->nodes[n].event_fn_idx = (int32_t)f;
                        break;
                    }
                }
            }
        }
    }

    free(all_decls.items);
    return p;

fail:
    free(all_decls.items);
    pv_program_destroy(p);
    return NULL;
}

/* ============================= IR VM + DYNAMIC WIN32 FFI ============================= */

static uint32_t vm_slot_sz(const Type *t) {
    return (t && t->size > 0) ? t->size : 8u;
}

static uint64_t vm_read_scalar(const uint8_t *mem, const Type *t) {
    uint32_t sz = vm_slot_sz(t);
    bool is_signed = t && !type_is_float(t) && t->is_signed;
    if (sz == 1u) { uint8_t v = *mem; return is_signed ? (uint64_t)(int64_t)(int8_t)v : (uint64_t)v; }
    if (sz == 2u) { uint16_t v; memcpy(&v, mem, 2); return is_signed ? (uint64_t)(int64_t)(int16_t)v : (uint64_t)v; }
    if (sz == 4u) { uint32_t v; memcpy(&v, mem, 4); return is_signed ? (uint64_t)(int64_t)(int32_t)v : (uint64_t)v; }
    uint64_t v = 0; memcpy(&v, mem, 8); return v;
}

static void vm_write_scalar(uint8_t *mem, const Type *t, uint64_t val) {
    uint32_t sz = vm_slot_sz(t);
    if (t && t->kind == TY_BOOL) val = val ? 1u : 0u;
    if (sz == 1u)      { uint8_t v = (uint8_t)val; memcpy(mem, &v, 1); }
    else if (sz == 2u) { uint16_t v = (uint16_t)val; memcpy(mem, &v, 2); }
    else if (sz == 4u) { uint32_t v = (uint32_t)val; memcpy(mem, &v, 4); }
    else               { memcpy(mem, &val, 8); }
}

static double vm_read_float(const uint8_t *mem, const Type *t) {
    if (t && t->kind == TY_F32) { float f; memcpy(&f, mem, 4); return (double)f; }
    double d; memcpy(&d, mem, 8); return d;
}

static void vm_write_float(uint8_t *mem, const Type *t, double d) {
    if (t && t->kind == TY_F32) { float f = (float)d; memcpy(mem, &f, 4); }
    else                        { memcpy(mem, &d, 8); }
}

static int32_t pv_find_widget(const PvProgram *p, int32_t widget_id) {
    for (int32_t i = 0; i < p->node_count; i++) {
        if (p->nodes[i].widget_id == widget_id) return i;
    }
    return -1;
}

static size_t pv_fmt_append(PvProgram *p, const char *s, size_t len) {
    if (p->fmt_pos + len + 1u >= p->fmt_cap) {
        size_t nc = p->fmt_cap ? p->fmt_cap * 2u : 65536u;
        while (nc < p->fmt_pos + len + 1u) nc *= 2u;
        char *g = (char *)realloc(p->fmt_buf, nc);
        if (!g) return 0;
        p->fmt_buf = g;
        p->fmt_cap = nc;
    }
    if (len > 0) memcpy(p->fmt_buf + p->fmt_pos, s, len);
    p->fmt_pos += len;
    return len;
}

static CzFfiTrampFn pv_get_ffi_trampoline(void) {
#if defined(_M_X64) || defined(__x86_64__)
    static CzFfiTrampFn cached = NULL;
    static bool initialized = false;
    if (initialized) return cached;
    initialized = true;

    /* MS x64 ABI W^X trampoline: mirrors args[0..3] into both GPR & XMM,
     * copies args[4..15] onto stack, invokes call->proc, captures rax & xmm0. */
    static const uint8_t code[] = {
        0x53,                                     /* push rbx */
        0x56,                                     /* push rsi */
        0x57,                                     /* push rdi */
        0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00, /* sub rsp, 0x80 */
        0x48, 0x89, 0xCB,                         /* mov rbx, rcx */
        0xB9, 0x0C, 0x00, 0x00, 0x00,             /* mov ecx, 12 */
        0x48, 0x8D, 0x73, 0x28,                   /* lea rsi, [rbx + 40] */
        0x48, 0x8D, 0x7C, 0x24, 0x20,             /* lea rdi, [rsp + 32] */
        0xFC,                                     /* cld */
        0xF3, 0x48, 0xA5,                         /* rep movsq */
        0x48, 0x8B, 0x4B, 0x08,                   /* mov rcx, [rbx + 8] */
        0x48, 0x8B, 0x53, 0x10,                   /* mov rdx, [rbx + 16] */
        0x4C, 0x8B, 0x43, 0x18,                   /* mov r8,  [rbx + 24] */
        0x4C, 0x8B, 0x4B, 0x20,                   /* mov r9,  [rbx + 32] */
        0x66, 0x48, 0x0F, 0x6E, 0xC1,             /* movq xmm0, rcx */
        0x66, 0x48, 0x0F, 0x6E, 0xCA,             /* movq xmm1, rdx */
        0x66, 0x49, 0x0F, 0x6E, 0xD0,             /* movq xmm2, r8 */
        0x66, 0x49, 0x0F, 0x6E, 0xD9,             /* movq xmm3, r9 */
        0xFF, 0x13,                               /* call qword ptr [rbx] */
        0x48, 0x89, 0x83, 0x88, 0x00, 0x00, 0x00, /* mov [rbx + 136], rax */
        0x66, 0x48, 0x0F, 0x7E, 0xC1,             /* movq rcx, xmm0 */
        0x48, 0x89, 0x8B, 0x90, 0x00, 0x00, 0x00, /* mov [rbx + 144], rcx */
        0x48, 0x81, 0xC4, 0x80, 0x00, 0x00, 0x00, /* add rsp, 0x80 */
        0x5F,                                     /* pop rdi */
        0x5E,                                     /* pop rsi */
        0x5B,                                     /* pop rbx */
        0xC3                                      /* ret */
    };

    void *mem = VirtualAlloc(NULL, sizeof(code), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) return NULL;
    memcpy(mem, code, sizeof(code));
    DWORD old_prot = 0;
    if (!VirtualProtect(mem, sizeof(code), PAGE_EXECUTE_READ, &old_prot)) {
        VirtualFree(mem, 0, MEM_RELEASE);
        return NULL;
    }
    FlushInstructionCache(GetCurrentProcess(), mem, sizeof(code));
    memcpy(&cached, &mem, sizeof(cached));
    return cached;
#else
    return NULL;
#endif
}

static uint64_t vm_call_extern(PvProgram *p, const IrFunc *fn, const IrInstr *ins, uint8_t *mem, const size_t *offs) {
    if (ins->sym_index >= p->ir.extern_count) return 0;
    const IrExtern *ext = &p->ir.externs[ins->sym_index];

    /* Intercept ExitProcess so preview/CLI VM returns cleanly instead of killing cz.exe. */
    if (str_eq_cstr(ext->sym_name, "ExitProcess")) {
        int code = 0;
        if (ins->arg_count > 0) {
            code = (int)(uint32_t)vm_read_scalar(mem + offs[ins->args[0]], fn->slots[ins->args[0]].type);
        }
        p->exit_code = code;
        p->exit_requested = true;
        return 0;
    }

    if (ins->arg_count > PV_FFI_MAX_ARGS) {
        fprintf(stderr, "[cz preview] warn: simbol FFI '%.*s' melebihi %u argumen (%u)\n",
                (int)ext->sym_name.len, ext->sym_name.data, (unsigned)PV_FFI_MAX_ARGS, ins->arg_count);
        return 0;
    }

    FARPROC proc = pv_resolve_extern(p, ext);
    if (!proc) {
        fprintf(stderr, "[cz preview] warn: simbol FFI tidak ditemukan: %.*s (%.*s)\n",
                (int)ext->sym_name.len, ext->sym_name.data,
                (int)ext->lib_name.len, ext->lib_name.data);
        return 0;
    }

    CzFfiCall call;
    memset(&call, 0, sizeof(call));
    memcpy(&call.proc, &proc, sizeof(call.proc));
    for (uint32_t i = 0; i < ins->arg_count; i++) {
        const Type *at = fn->slots[ins->args[i]].type;
        if (type_needs_indirect_abi(at)) {
            call.args[i] = (uint64_t)(uintptr_t)(mem + offs[ins->args[i]]);
        } else {
            call.args[i] = vm_read_scalar(mem + offs[ins->args[i]], at);
        }
    }

    CzFfiTrampFn tramp = pv_get_ffi_trampoline();
    uint64_t rv = 0;
    if (tramp) {
        tramp(&call);
        rv = (ins->type && type_is_float(ins->type)) ? call.ret_xmm : call.ret_gpr;
    } else {
        CzFfiFn12 fn12 = NULL;
        memcpy(&fn12, &proc, sizeof(fn12));
        rv = fn12(call.args[0], call.args[1], call.args[2], call.args[3],
                  call.args[4], call.args[5], call.args[6], call.args[7],
                  call.args[8], call.args[9], call.args[10], call.args[11]);
    }
    if (ins->type && ins->type->kind == TY_BOOL) return (rv & 0xFFFFFFFFu) ? 1u : 0u;
    return rv;
}

static uint64_t vm_exec_func(
    PvCtx *ctx,
    uint32_t fn_idx,
    const uint8_t *const *arg_ptrs,
    uint32_t arg_count,
    uint8_t *ret_out,
    int depth
) {
    PvProgram *p = ctx->prog;
    if (!p || p->exit_requested || fn_idx >= p->ir.func_count || depth >= PV_MAX_CALLS) return 0;
    const IrFunc *fn = &p->ir.funcs[fn_idx];

    size_t *offs = (size_t *)calloc(fn->slot_count ? fn->slot_count : 1u, sizeof(size_t));
    int32_t *label_pc = (int32_t *)malloc((fn->label_count ? fn->label_count : 1u) * sizeof(int32_t));
    if (!offs || !label_pc) { free(offs); free(label_pc); return 0; }
    for (uint32_t l = 0; l < fn->label_count; l++) label_pc[l] = -1;

    size_t frame_sz = 0;
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        const Type *t = fn->slots[s].type;
        uint32_t sz = vm_slot_sz(t);
        uint32_t al = (t && t->align > 0) ? (t->align > 8u ? 8u : t->align) : 8u;
        frame_sz = pv_align_up(frame_sz, al);
        offs[s] = frame_sz;
        frame_sz += sz;
    }
    uint8_t *mem = (uint8_t *)calloc(frame_sz ? frame_sz : 8u, 1u);
    if (!mem) { free(offs); free(label_pc); return 0; }

    uint32_t p_idx = 0;
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        if (!fn->slots[s].is_param) continue;
        if (p_idx < arg_count && arg_ptrs[p_idx]) {
            memcpy(mem + offs[s], arg_ptrs[p_idx], vm_slot_sz(fn->slots[s].type));
        }
        p_idx++;
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_LABEL && fn->instrs[i].label_id < fn->label_count) {
            label_pc[fn->instrs[i].label_id] = (int32_t)i;
        }
    }

    uint64_t ret_scalar = 0;
    int32_t pc = 0;
    while (!p->exit_requested && pc >= 0 && (uint32_t)pc < fn->instr_count) {
        const IrInstr *ins = &fn->instrs[pc++];
        switch (ins->op) {
            case IR_NOP:
            case IR_LABEL:
                break;
            case IR_CONST_INT:
            case IR_CONST_BOOL:
            case IR_CONST_FLOAT:
                vm_write_scalar(mem + offs[ins->dst], ins->type, ins->imm_u64);
                break;
            case IR_CONST_NULL:
                vm_write_scalar(mem + offs[ins->dst], ins->type, 0);
                break;
            case IR_CONST_STR: {
                const IrString *s = &p->ir.strings[ins->str_id];
                uint64_t ptr_v = (uint64_t)(uintptr_t)s->data.data;
                uint64_t len_v = (uint64_t)s->data.len;
                memcpy(mem + offs[ins->dst], &ptr_v, 8);
                memcpy(mem + offs[ins->dst] + 8, &len_v, 8);
                break;
            }
            case IR_ZERO_MEM:
                memset(mem + offs[ins->dst], 0, (size_t)ins->imm_u64);
                break;
            case IR_COPY:
                memcpy(mem + offs[ins->dst], mem + offs[ins->a], vm_slot_sz(ins->type));
                break;
            case IR_ADDR_OF: {
                uint64_t addr = (uint64_t)(uintptr_t)(mem + offs[ins->a]);
                memcpy(mem + offs[ins->dst], &addr, 8);
                break;
            }
            case IR_FIELD_PTR: {
                uint64_t base = vm_read_scalar(mem + offs[ins->a], NULL) + ins->imm_u64;
                memcpy(mem + offs[ins->dst], &base, 8);
                break;
            }
            case IR_INDEX_PTR: {
                uint64_t base = vm_read_scalar(mem + offs[ins->a], NULL);
                uint64_t idx = vm_read_scalar(mem + offs[ins->b], fn->slots[ins->b].type);
                uint64_t res = base + idx * ins->imm_u64;
                memcpy(mem + offs[ins->dst], &res, 8);
                break;
            }
            case IR_LOAD: {
                const uint8_t *src = (const uint8_t *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                if (src) memcpy(mem + offs[ins->dst], src, vm_slot_sz(ins->type));
                break;
            }
            case IR_STORE: {
                uint8_t *dst = (uint8_t *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                if (dst) memcpy(dst, mem + offs[ins->b], vm_slot_sz(ins->src_type));
                break;
            }
            case IR_STR_PTR:
                memcpy(mem + offs[ins->dst], mem + offs[ins->a], 8);
                break;
            case IR_STR_LEN:
                memcpy(mem + offs[ins->dst], mem + offs[ins->a] + 8, 8);
                break;
            case IR_CAST:
                vm_write_scalar(mem + offs[ins->dst], ins->type, vm_read_scalar(mem + offs[ins->a], fn->slots[ins->a].type));
                break;
            case IR_ITOF: {
                double d = (ins->src_type && ins->src_type->is_signed)
                    ? (double)(int64_t)vm_read_scalar(mem + offs[ins->a], ins->src_type)
                    : (double)vm_read_scalar(mem + offs[ins->a], ins->src_type);
                vm_write_float(mem + offs[ins->dst], ins->type, d);
                break;
            }
            case IR_FTOI:
                vm_write_scalar(mem + offs[ins->dst], ins->type, (uint64_t)(int64_t)vm_read_float(mem + offs[ins->a], ins->src_type));
                break;
            case IR_FCAST:
                vm_write_float(mem + offs[ins->dst], ins->type, vm_read_float(mem + offs[ins->a], ins->src_type));
                break;
            case IR_NEG:
                vm_write_scalar(mem + offs[ins->dst], ins->type, (uint64_t)(-(int64_t)vm_read_scalar(mem + offs[ins->a], ins->type)));
                break;
            case IR_NOT: {
                uint64_t v = vm_read_scalar(mem + offs[ins->a], ins->type);
                vm_write_scalar(mem + offs[ins->dst], ins->type, (ins->type && ins->type->kind == TY_BOOL) ? (v ^ 1u) : ~v);
                break;
            }
            case IR_ADD: case IR_SUB: case IR_MUL: case IR_DIV: case IR_MOD:
            case IR_AND: case IR_OR: case IR_XOR: case IR_SHL: case IR_SHR: {
                uint64_t a = vm_read_scalar(mem + offs[ins->a], ins->type);
                uint64_t b = vm_read_scalar(mem + offs[ins->b], ins->type);
                uint64_t r = 0;
                bool is_s = ins->type && ins->type->is_signed;
                if (ins->op == IR_ADD)      r = a + b;
                else if (ins->op == IR_SUB) r = a - b;
                else if (ins->op == IR_MUL) r = a * b;
                else if (ins->op == IR_DIV) r = (b == 0) ? 0 : (is_s ? (uint64_t)((int64_t)a / (int64_t)b) : (a / b));
                else if (ins->op == IR_MOD) r = (b == 0) ? 0 : (is_s ? (uint64_t)((int64_t)a % (int64_t)b) : (a % b));
                else if (ins->op == IR_AND) r = a & b;
                else if (ins->op == IR_OR)  r = a | b;
                else if (ins->op == IR_XOR) r = a ^ b;
                else if (ins->op == IR_SHL) r = a << (b & 63u);
                else if (ins->op == IR_SHR) r = is_s ? (uint64_t)((int64_t)a >> (b & 63u)) : (a >> (b & 63u));
                vm_write_scalar(mem + offs[ins->dst], ins->type, r);
                break;
            }
            case IR_FNEG:
                vm_write_float(mem + offs[ins->dst], ins->type, -vm_read_float(mem + offs[ins->a], ins->type));
                break;
            case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: {
                double a = vm_read_float(mem + offs[ins->a], ins->type);
                double b = vm_read_float(mem + offs[ins->b], ins->type);
                double r = 0.0;
                if (ins->op == IR_FADD)      r = a + b;
                else if (ins->op == IR_FSUB) r = a - b;
                else if (ins->op == IR_FMUL) r = a * b;
                else                         r = a / b;
                vm_write_float(mem + offs[ins->dst], ins->type, r);
                break;
            }
            case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
            case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                uint64_t a = vm_read_scalar(mem + offs[ins->a], ins->src_type);
                uint64_t b = vm_read_scalar(mem + offs[ins->b], ins->src_type);
                bool is_s = ins->src_type && ins->src_type->is_signed;
                bool res = false;
                if (ins->op == IR_CMP_EQ)      res = (a == b);
                else if (ins->op == IR_CMP_NE) res = (a != b);
                else if (ins->op == IR_CMP_LT) res = is_s ? ((int64_t)a < (int64_t)b)  : (a < b);
                else if (ins->op == IR_CMP_LE) res = is_s ? ((int64_t)a <= (int64_t)b) : (a <= b);
                else if (ins->op == IR_CMP_GT) res = is_s ? ((int64_t)a > (int64_t)b)  : (a > b);
                else                           res = is_s ? ((int64_t)a >= (int64_t)b) : (a >= b);
                vm_write_scalar(mem + offs[ins->dst], ins->type, res ? 1u : 0u);
                break;
            }
            case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
            case IR_FCMP_LE: case IR_FCMP_GT: case IR_FCMP_GE: {
                double a = vm_read_float(mem + offs[ins->a], ins->src_type);
                double b = vm_read_float(mem + offs[ins->b], ins->src_type);
                bool res = false;
                if (ins->op == IR_FCMP_EQ)      res = (a == b);
                else if (ins->op == IR_FCMP_NE) res = (a != b);
                else if (ins->op == IR_FCMP_LT) res = (a < b);
                else if (ins->op == IR_FCMP_LE) res = (a <= b);
                else if (ins->op == IR_FCMP_GT) res = (a > b);
                else                            res = (a >= b);
                vm_write_scalar(mem + offs[ins->dst], ins->type, res ? 1u : 0u);
                break;
            }
            case IR_JMP:
                if (ins->label_id < fn->label_count && label_pc[ins->label_id] >= 0) pc = label_pc[ins->label_id];
                break;
            case IR_JMP_IF:
                if (vm_read_scalar(mem + offs[ins->a], fn->slots[ins->a].type) != 0 &&
                    ins->label_id < fn->label_count && label_pc[ins->label_id] >= 0) {
                    pc = label_pc[ins->label_id];
                }
                break;
            case IR_JMP_UNLESS:
                if (vm_read_scalar(mem + offs[ins->a], fn->slots[ins->a].type) == 0 &&
                    ins->label_id < fn->label_count && label_pc[ins->label_id] >= 0) {
                    pc = label_pc[ins->label_id];
                }
                break;
            case IR_LOAD_GLOBAL:
                if (p->global_mem && ins->sym_index < p->ir.global_count) {
                    memcpy(mem + offs[ins->dst], p->global_mem + p->global_offs[ins->sym_index], vm_slot_sz(ins->type));
                }
                break;
            case IR_STORE_GLOBAL:
                if (p->global_mem && ins->sym_index < p->ir.global_count) {
                    memcpy(p->global_mem + p->global_offs[ins->sym_index], mem + offs[ins->a], vm_slot_sz(ins->src_type));
                }
                break;
            case IR_ADDR_GLOBAL:
                if (p->global_mem && ins->sym_index < p->ir.global_count) {
                    uint64_t addr = (uint64_t)(uintptr_t)(p->global_mem + p->global_offs[ins->sym_index]);
                    memcpy(mem + offs[ins->dst], &addr, 8);
                }
                break;
            case IR_ADDR_FN: {
                uint64_t zero = 0;
                memcpy(mem + offs[ins->dst], &zero, 8);
                break;
            }
            case IR_CALL_IND: {
                uint64_t zero = 0;
                if (ins->dst >= 0) memcpy(mem + offs[ins->dst], &zero, 8);
                break;
            }
            case IR_FMT_BEGIN: {
                if (p->fmt_pos > p->fmt_cap / 2u) p->fmt_pos = 0;
                uint64_t base = (uint64_t)(uintptr_t)(p->fmt_buf + p->fmt_pos);
                uint64_t zero = 0;
                memcpy(mem + offs[ins->dst], &base, 8);
                memcpy(mem + offs[ins->dst] + 8, &zero, 8);
                break;
            }
            case IR_FMT_APPEND_STR: {
                const char *sp = (const char *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                uint64_t sl = 0; memcpy(&sl, mem + offs[ins->a] + 8, 8);
                size_t copied = sp ? pv_fmt_append(p, sp, (size_t)sl) : 0;
                uint64_t cur = 0; memcpy(&cur, mem + offs[ins->dst] + 8, 8);
                cur += (uint64_t)copied;
                memcpy(mem + offs[ins->dst] + 8, &cur, 8);
                break;
            }
            case IR_FMT_APPEND_INT: {
                char num[64];
                size_t nlen = 0;
                if (ins->src_type && ins->src_type->kind == TY_BOOL) {
                    bool bv = vm_read_scalar(mem + offs[ins->a], ins->src_type) != 0;
                    const char *bs = bv ? "true" : "false";
                    nlen = strlen(bs);
                    memcpy(num, bs, nlen);
                } else if (ins->src_type && ins->src_type->is_signed) {
                    int64_t sv = (int64_t)vm_read_scalar(mem + offs[ins->a], ins->src_type);
                    int r = snprintf(num, sizeof(num), "%lld", (long long)sv);
                    nlen = (r > 0) ? (size_t)r : 0;
                } else {
                    uint64_t uv = vm_read_scalar(mem + offs[ins->a], ins->src_type);
                    int r = snprintf(num, sizeof(num), "%llu", (unsigned long long)uv);
                    nlen = (r > 0) ? (size_t)r : 0;
                }
                size_t copied = pv_fmt_append(p, num, nlen);
                uint64_t cur = 0; memcpy(&cur, mem + offs[ins->dst] + 8, 8);
                cur += (uint64_t)copied;
                memcpy(mem + offs[ins->dst] + 8, &cur, 8);
                break;
            }
            case IR_FMT_FINISH:
                (void)pv_fmt_append(p, "", 1u);
                break;
            case IR_UI_SET_TEXT: {
                int32_t idx = pv_find_widget(p, (int32_t)ins->imm_u64);
                if (idx >= 0) {
                    const char *sp = (const char *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                    uint64_t sl = 0; memcpy(&sl, mem + offs[ins->a] + 8, 8);
                    pv_copy_cstr(p->nodes[idx].text, PV_TEXT_CAP, sp, (size_t)sl);
                }
                break;
            }
            case IR_UI_GET_TEXT: {
                int32_t idx = pv_find_widget(p, (int32_t)ins->imm_u64);
                const char *sp = (idx >= 0) ? p->nodes[idx].text : "";
                uint64_t sp_u = (uint64_t)(uintptr_t)sp;
                uint64_t sl = (uint64_t)strlen(sp);
                memcpy(mem + offs[ins->dst], &sp_u, 8);
                memcpy(mem + offs[ins->dst] + 8, &sl, 8);
                break;
            }
            case IR_UI_SET_VALUE: {
                int32_t idx = pv_find_widget(p, (int32_t)ins->imm_u64);
                if (idx >= 0) {
                    int64_t v = (int64_t)vm_read_scalar(mem + offs[ins->a], ins->src_type);
                    p->nodes[idx].value = (int32_t)v;
                    if (p->nodes[idx].kind == PV_NODE_CHECKBOX) p->nodes[idx].checked = v ? 1 : 0;
                }
                break;
            }
            case IR_UI_GET_VALUE: {
                int32_t idx = pv_find_widget(p, (int32_t)ins->imm_u64);
                int64_t v = 0;
                if (idx >= 0) {
                    v = (p->nodes[idx].kind == PV_NODE_CHECKBOX) ? (p->nodes[idx].checked ? 1 : 0) : (int64_t)p->nodes[idx].value;
                }
                vm_write_scalar(mem + offs[ins->dst], ins->type, (uint64_t)v);
                break;
            }
            case IR_UI_MARK_DIRTY:
                if (ctx->hwnd) {
                    int32_t idx = pv_find_widget(p, (int32_t)ins->imm_u64);
                    if (idx >= 0) InvalidateRect(ctx->hwnd, &p->nodes[idx].rect, FALSE);
                    else          InvalidateRect(ctx->hwnd, NULL, FALSE);
                }
                break;
            case IR_CALL: {
                const uint8_t **cargs = ins->arg_count
                    ? (const uint8_t **)malloc(ins->arg_count * sizeof(const uint8_t *))
                    : NULL;
                for (uint32_t a = 0; a < ins->arg_count; a++) cargs[a] = mem + offs[ins->args[a]];
                uint8_t *rdst = (ins->dst >= 0) ? (mem + offs[ins->dst]) : NULL;
                vm_exec_func(ctx, ins->sym_index, cargs, ins->arg_count, rdst, depth + 1);
                free(cargs);
                break;
            }
            case IR_EXTERN_CALL: {
                uint64_t rv = vm_call_extern(p, fn, ins, mem, offs);
                if (ins->dst >= 0 && !p->exit_requested) {
                    vm_write_scalar(mem + offs[ins->dst], ins->type, rv);
                }
                break;
            }
            case IR_ASM:
            case IR_FENCE:
                break;
            case IR_TRAP:
                free(offs); free(mem);
                return false;
            case IR_SIMD_DOT_F32: {
                const float *pa = (const float *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                const float *pb = (const float *)(uintptr_t)vm_read_scalar(mem + offs[ins->b], NULL);
                size_t n = (size_t)vm_read_scalar(mem + offs[ins->args[0]], fn->slots[ins->args[0]].type);
                float sum = 0.0f;
                if (pa && pb) { for (size_t i = 0; i < n; i++) sum += pa[i] * pb[i]; }
                memcpy(mem + offs[ins->dst], &sum, 4);
                break;
            }
            case IR_SIMD_DOT_F64: {
                const double *pa = (const double *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                const double *pb = (const double *)(uintptr_t)vm_read_scalar(mem + offs[ins->b], NULL);
                size_t n = (size_t)vm_read_scalar(mem + offs[ins->args[0]], fn->slots[ins->args[0]].type);
                double sum = 0.0;
                if (pa && pb) { for (size_t i = 0; i < n; i++) sum += pa[i] * pb[i]; }
                memcpy(mem + offs[ins->dst], &sum, 8);
                break;
            }
            case IR_SIMD_BLEND_PREMUL: {
                uint8_t *pd = (uint8_t *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                const uint8_t *ps = (const uint8_t *)(uintptr_t)vm_read_scalar(mem + offs[ins->b], NULL);
                size_t n = (size_t)vm_read_scalar(mem + offs[ins->args[0]], fn->slots[ins->args[0]].type);
                if (pd && ps) {
                    for (size_t i = 0; i < n; i++) {
                        uint32_t inv = 255u - (uint32_t)ps[i * 4 + 3];
                        for (size_t c = 0; c < 4; c++) {
                            uint32_t t = (uint32_t)pd[i * 4 + c] * inv + 128u;
                            uint32_t v = ((t + (t >> 8)) >> 8) + (uint32_t)ps[i * 4 + c];
                            pd[i * 4 + c] = (uint8_t)(v > 255u ? 255u : v);
                        }
                    }
                }
                break;
            }
            case IR_ATOMIC_LOAD: {
                const uint8_t *src = (const uint8_t *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                if (src) memcpy(mem + offs[ins->dst], src, vm_slot_sz(ins->type));
                break;
            }
            case IR_ATOMIC_STORE: {
                uint8_t *dst = (uint8_t *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                if (dst) memcpy(dst, mem + offs[ins->b], vm_slot_sz(ins->src_type));
                break;
            }
            case IR_ATOMIC_FAA: {
                uint8_t *ptr = (uint8_t *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                if (ptr) {
                    size_t sz = vm_slot_sz(ins->type);
                    uint64_t oldv = 0, addv = vm_read_scalar(mem + offs[ins->b], ins->type);
                    memcpy(&oldv, ptr, sz);
                    memcpy(mem + offs[ins->dst], &oldv, sz);
                    uint64_t newv = oldv + addv;
                    memcpy(ptr, &newv, sz);
                }
                break;
            }
            case IR_ATOMIC_CAS: {
                uint8_t *ptr = (uint8_t *)(uintptr_t)vm_read_scalar(mem + offs[ins->a], NULL);
                if (ptr) {
                    size_t sz = vm_slot_sz(ins->type);
                    uint64_t oldv = 0, expv = vm_read_scalar(mem + offs[ins->b], ins->type);
                    uint64_t desv = vm_read_scalar(mem + offs[ins->args[0]], ins->type);
                    memcpy(&oldv, ptr, sz);
                    memcpy(mem + offs[ins->dst], &oldv, sz);
                    if (oldv == expv) memcpy(ptr, &desv, sz);
                }
                break;
            }
            case IR_RET:
                if (ins->a >= 0) {
                    if (ret_out) memcpy(ret_out, mem + offs[ins->a], vm_slot_sz(fn->ret_type));
                    if (!fn->ret_type || !type_is_aggregate(fn->ret_type)) {
                        ret_scalar = vm_read_scalar(mem + offs[ins->a], fn->ret_type);
                    }
                }
                goto done;
        }
    }

done:
    free(mem);
    free(offs);
    free(label_pc);
    return ret_scalar;
}

/* ============================= WIN32 LIVE PREVIEW UI ============================= */

static int32_t pv_measure_height(const PvProgram *p, int32_t idx) {
    const PvNode *n = &p->nodes[idx];
    if (n->kind == PV_NODE_LABEL)    return (n->font_size > 0 ? n->font_size : 14) + 12;
    if (n->kind == PV_NODE_BUTTON || n->kind == PV_NODE_INPUT) return 38;
    if (n->kind == PV_NODE_CHECKBOX) return 30;
    if (n->kind == PV_NODE_PROGRESS) return 22;
    if (n->kind == PV_NODE_SLIDER)   return 28;
    if (n->kind == PV_NODE_TEXTAREA) return 68;
    if (n->kind == PV_NODE_TAB)      return 28;
    if (n->kind == PV_NODE_LIST)     return 64;
    if (n->kind == PV_NODE_TABLE)    return 108;
    if (n->kind == PV_NODE_ROW) {
        int32_t max_h = 0;
        for (int32_t i = 0; i < p->node_count; i++) {
            if (p->nodes[i].parent_idx != idx) continue;
            int32_t h = pv_measure_height(p, i);
            if (h > max_h) max_h = h;
        }
        return max_h + n->padding * 2;
    }
    int32_t total = n->padding * 2, ch = 0;
    for (int32_t i = 0; i < p->node_count; i++) {
        if (p->nodes[i].parent_idx != idx) continue;
        if (ch > 0) total += n->gap;
        total += pv_measure_height(p, i);
        ch++;
    }
    return total;
}

static void pv_layout_subtree(PvProgram *p, int32_t idx, RECT box) {
    PvNode *n = &p->nodes[idx];
    n->rect = box;
    if (n->kind != PV_NODE_COLUMN && n->kind != PV_NODE_ROW) return;
    int32_t pad = n->padding, gap = n->gap;
    int32_t ix = box.left + pad, iy = box.top + pad;
    int32_t iw = (box.right - box.left) - pad * 2;
    if (iw < 0) iw = 0;
    int32_t cc = 0;
    for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].parent_idx == idx) cc++;
    if (cc == 0) return;
    if (n->kind == PV_NODE_COLUMN) {
        int32_t y = iy;
        for (int32_t i = 0; i < p->node_count; i++) {
            if (p->nodes[i].parent_idx != idx) continue;
            int32_t h = pv_measure_height(p, i);
            RECT cr = { ix, y, ix + iw, y + h };
            pv_layout_subtree(p, i, cr);
            y += h + gap;
        }
    } else {
        int32_t cw = (iw - gap * (cc - 1)) / cc;
        if (cw < 20) cw = 20;
        int32_t x = ix;
        for (int32_t i = 0; i < p->node_count; i++) {
            if (p->nodes[i].parent_idx != idx) continue;
            int32_t h = pv_measure_height(p, i);
            RECT cr = { x, iy, x + cw, iy + h };
            pv_layout_subtree(p, i, cr);
            x += cw + gap;
        }
    }
}

static void pv_relayout(PvCtx *ctx) {
    if (!ctx || !ctx->hwnd || !ctx->prog) return;
    RECT client;
    GetClientRect(ctx->hwnd, &client);
    for (int32_t i = 0; i < ctx->prog->node_count; i++) {
        if (ctx->prog->nodes[i].parent_idx < 0) pv_layout_subtree(ctx->prog, i, client);
    }
}

static int32_t pv_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int32_t pv_split_cnt(const char *s) {
    if (!s || !s[0]) return 1;
    int32_t cnt = 1;
    for (size_t i = 0; s[i]; i++) if (s[i] == '|' || s[i] == '\n') cnt++;
    return cnt;
}
static int32_t pv_split_get(const char *s, int32_t idx, const char **out_p) {
    int32_t cur = 0; size_t st = 0, i = 0;
    for (;;) {
        char c = s[i];
        if (c == '|' || c == '\n' || c == '\0') {
            if (cur == idx) { *out_p = s + st; return (int32_t)(i - st); }
            if (c == '\0') break;
            cur++; st = i + 1u;
        }
        i++;
    }
    *out_p = s; return 0;
}

static int32_t pv_hit_interactive(const PvCtx *ctx, int x, int y) {
    if (!ctx || !ctx->prog) return -1;
    POINT pt = { x, y };
    for (int32_t i = 0; i < ctx->prog->node_count; i++) {
        int32_t k = ctx->prog->nodes[i].kind;
        if ((k == PV_NODE_BUTTON || k == PV_NODE_INPUT || k == PV_NODE_CHECKBOX ||
             k == PV_NODE_SLIDER || k == PV_NODE_TEXTAREA || k == PV_NODE_TAB || k == PV_NODE_LIST || k == PV_NODE_TABLE) &&
            PtInRect(&ctx->prog->nodes[i].rect, pt)) {
            return i;
        }
    }
    return -1;
}

static void pv_update_title(PvCtx *ctx) {
    if (!ctx || !ctx->hwnd || !ctx->prog) return;
    char buf[PV_TEXT_CAP + 64];
    snprintf(buf, sizeof(buf), "%s [Cz Live Preview%s]", ctx->prog->title, ctx->has_error ? " - RELOAD ERR" : "");
    wchar_t wt[PV_TEXT_CAP + 64];
    pv_utf8_to_wide(buf, wt, (int)(sizeof(wt) / sizeof(wt[0])));
    SetWindowTextW(ctx->hwnd, wt);
}

static bool pv_try_reload(PvCtx *ctx) {
    DiagList diags;
    diag_init(&diags);
    PvProgram *next = pv_load_program(ctx->input_path, ctx->opts->opt_level, &diags);
    if (!next) {
        StrBuf sb;
        strbuf_init(&sb);
        diag_format_all(&diags, &sb);
        if (sb.data) fputs(sb.data, stderr);
        strbuf_destroy(&sb);
        diag_destroy(&diags);
        ctx->has_error = true;
        pv_update_title(ctx);
        return false;
    }
    diag_destroy(&diags);

    PvProgram *old = ctx->prog;
    ctx->prog = next;
    ctx->hover_idx = -1;
    ctx->press_idx = -1;
    ctx->focus_idx = -1;
    ctx->has_error = false;
    pv_relayout(ctx);
    if (next->on_load_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)next->on_load_fn_idx, NULL, 0, NULL, 0);
    pv_update_title(ctx);
    if (ctx->hwnd) InvalidateRect(ctx->hwnd, NULL, FALSE);
    pv_program_destroy(old);
    fprintf(stderr, "[cz preview] reloaded %s (%d nodes)\n", ctx->input_path, next->node_count);
    return true;
}

static void pv_check_hot_reload(PvCtx *ctx) {
    if (!ctx || !ctx->prog) return;
    bool changed = false;
    for (size_t i = 0; i < ctx->prog->file_count; i++) {
        FILETIME ft;
        if (pv_get_mtime(ctx->prog->files[i].path, &ft)) {
            if (CompareFileTime(&ft, &ctx->prog->files[i].mtime) != 0) {
                ctx->prog->files[i].mtime = ft;
                changed = true;
            }
        }
    }
    if (changed) pv_try_reload(ctx);
}

static void pv_paint(PvCtx *ctx, HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT client;
    GetClientRect(hwnd, &client);
    int cw = client.right - client.left, ch = client.bottom - client.top;
    HDC memdc = (cw > 0 && ch > 0) ? CreateCompatibleDC(hdc) : NULL;
    HBITMAP membmp = memdc ? CreateCompatibleBitmap(hdc, cw, ch) : NULL;
    HBITMAP oldbmp = (memdc && membmp) ? (HBITMAP)SelectObject(memdc, membmp) : NULL;
    HDC dst = (memdc && membmp) ? memdc : hdc;

    const PvProgram *p = ctx->prog;
    int dark = p ? p->dark_theme : 1;
    uint32_t bg_rgb     = dark ? CZ_UI_BG_DARK        : CZ_UI_BG_LIGHT;
    uint32_t fg_rgb     = dark ? CZ_UI_FG_DARK        : CZ_UI_FG_LIGHT;
    uint32_t btn_rgb    = dark ? CZ_UI_BTN_BG_DARK    : CZ_UI_BTN_BG_LIGHT;
    uint32_t btnhv_rgb  = dark ? CZ_UI_BTN_HV_DARK    : CZ_UI_BTN_HV_LIGHT;
    uint32_t inp_rgb    = dark ? CZ_UI_INP_BG_DARK    : CZ_UI_INP_BG_LIGHT;
    uint32_t border_rgb = dark ? CZ_UI_BORDER_DARK    : CZ_UI_BORDER_LIGHT;
    uint32_t tabact_rgb = dark ? CZ_UI_TAB_ACT_DARK   : CZ_UI_TAB_ACT_LIGHT;
    uint32_t tabidl_rgb = dark ? CZ_UI_BAR_DARK       : CZ_UI_TAB_IDLE_LIGHT;
    uint32_t acc_rgb    = CZ_UI_ACCENT;

    int dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    if (dpi_y <= 0) dpi_y = 96;
    float dscale = (float)dpi_y / 96.0f;

    if (cz_gdip_init(&g_pv_gdip)) {
        void *gr = cz_gdip_begin(&g_pv_gdip, dst);
        if (gr) {
            g_pv_gdip.clear(gr, CZ_UI_ARGB(bg_rgb));
            if (p) {
                wchar_t wbuf[PV_TEXT_CAP + 4];
                for (int32_t i = 0; i < p->node_count; i++) {
                    const PvNode *n = &p->nodes[i];
                    float x = (float)n->rect.left, y = (float)n->rect.top;
                    float w = (float)(n->rect.right - n->rect.left);
                    float h = (float)(n->rect.bottom - n->rect.top);
                    if (w <= 0.0f || h <= 0.0f) continue;

                    if (n->kind == PV_NODE_LABEL) {
                        uint32_t tc = (n->color_rgb != 0xFFFFFFFFu) ? (n->color_rgb & 0xFFFFFFu) : fg_rgb;
                        float fs = (float)(n->font_size > 0 ? n->font_size : 14) * dscale;
                        int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
                        cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, x, y, w, h, fs, n->font_bold, CZ_UI_ARGB(tc), 0);
                    } else if (n->kind == PV_NODE_BUTTON) {
                        uint32_t fill = (i == ctx->press_idx) ? acc_rgb : ((i == ctx->hover_idx) ? btnhv_rgb : btn_rgb);
                        uint32_t brd  = (i == ctx->press_idx) ? acc_rgb : border_rgb;
                        uint32_t tc   = (i == ctx->press_idx) ? CZ_UI_ACCENT_TEXT : fg_rgb;
                        cz_gdip_round_rect(&g_pv_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)CZ_UI_RADIUS_BTN,
                                           CZ_UI_ARGB(fill), CZ_UI_ARGB(brd), 1.0f);
                        int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
                        cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, x + 6.0f, y, w - 12.0f, h, 12.5f * dscale, 1, CZ_UI_ARGB(tc), 1);
                    } else if (n->kind == PV_NODE_INPUT) {
                        int foc = (i == ctx->focus_idx);
                        uint32_t brd = foc ? acc_rgb : border_rgb;
                        cz_gdip_round_rect(&g_pv_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)CZ_UI_RADIUS_INPUT,
                                           CZ_UI_ARGB(inp_rgb), CZ_UI_ARGB(brd), foc ? 2.0f : 1.0f);
                        int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
                        if (foc && wl < PV_TEXT_CAP) { wbuf[wl++] = L'|'; wbuf[wl] = 0; }
                        cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, x + 10.0f, y, w - 20.0f, h, 12.5f * dscale, 0, CZ_UI_ARGB(fg_rgb), 0);
                    } else if (n->kind == PV_NODE_CHECKBOX) {
                        float cy = y + h * 0.5f;
                        float bx = x + 2.0f, by = cy - 9.0f;
                        uint32_t cfill = n->checked ? acc_rgb : (dark ? btn_rgb : CZ_UI_INP_BG_LIGHT);
                        uint32_t cbrd  = n->checked ? acc_rgb : border_rgb;
                        cz_gdip_round_rect(&g_pv_gdip, gr, bx, by, 18.0f, 18.0f, (float)CZ_UI_RADIUS_CHECK,
                                           CZ_UI_ARGB(cfill), CZ_UI_ARGB(cbrd), 1.0f);
                        if (n->checked) cz_gdip_checkmark(&g_pv_gdip, gr, bx, by, CZ_UI_ARGB(CZ_UI_ACCENT_TEXT));
                        int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
                        cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, x + 28.0f, y, w - 28.0f, h, 12.5f * dscale, 0, CZ_UI_ARGB(fg_rgb), 0);
                    } else if (n->kind == PV_NODE_PROGRESS) {
                        int32_t pct = pv_clamp(n->value, 0, 100);
                        cz_gdip_round_rect(&g_pv_gdip, gr, x + 0.5f, y + 3.5f, w - 1.0f, h - 7.0f, (float)CZ_UI_RADIUS_PROG,
                                           CZ_UI_ARGB(btn_rgb), CZ_UI_ARGB(border_rgb), 1.0f);
                        float fw = ((w - 5.0f) * (float)pct) / 100.0f;
                        if (fw > 2.0f) {
                            cz_gdip_round_rect(&g_pv_gdip, gr, x + 2.5f, y + 5.5f, fw, h - 11.0f, 3.0f,
                                               CZ_UI_ARGB(acc_rgb), 0u, 0.0f);
                        }
                    } else if (n->kind == PV_NODE_SLIDER) {
                        int32_t pct = pv_clamp(n->value, 0, 100);
                        float cy = y + h * 0.5f;
                        float tw = (w > 14.0f) ? (w - 14.0f) : w;
                        float kx = x + 7.0f + (tw * (float)pct) / 100.0f;
                        cz_gdip_round_rect(&g_pv_gdip, gr, x + 7.0f, cy - 3.0f, tw, 6.0f, 3.0f,
                                           CZ_UI_ARGB(dark ? btnhv_rgb : btn_rgb), 0u, 0.0f);
                        if (kx > x + 7.0f) {
                            cz_gdip_round_rect(&g_pv_gdip, gr, x + 7.0f, cy - 3.0f, kx - (x + 7.0f), 6.0f, 3.0f,
                                               CZ_UI_ARGB(acc_rgb), 0u, 0.0f);
                        }
                        cz_gdip_circle(&g_pv_gdip, gr, kx, cy, 7.0f, CZ_UI_ARGB(CZ_UI_ACCENT_TEXT), CZ_UI_ARGB(acc_rgb), 2.0f);
                    } else if (n->kind == PV_NODE_TEXTAREA || n->kind == PV_NODE_LIST || n->kind == PV_NODE_TABLE) {
                        int foc = (i == ctx->focus_idx);
                        uint32_t brd = foc ? acc_rgb : border_rgb;
                        cz_gdip_round_rect(&g_pv_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)CZ_UI_RADIUS_AREA,
                                           CZ_UI_ARGB(inp_rgb), CZ_UI_ARGB(brd), foc ? 2.0f : 1.0f);
                        if (n->kind == PV_NODE_TABLE) {
                            int32_t rcnt = 1;
                            for (size_t si = 0; n->text[si]; si++) if (n->text[si] == '\n') rcnt++;
                            int32_t body_cnt = rcnt > 1 ? rcnt - 1 : 0;
                            int32_t sel = pv_clamp(n->value, 0, body_cnt > 0 ? body_cnt - 1 : 0);
                            float rh = (float)CZ_UI_LIST_ROW_H;
                            const char *hp = n->text;
                            const char *nl0 = strchr(hp, '\n');
                            size_t hl = nl0 ? (size_t)(nl0 - hp) : strlen(hp);
                            char hbuf[PV_TEXT_CAP]; pv_copy_cstr(hbuf, sizeof(hbuf), hp, hl);
                            int32_t cols = 1;
                            for (size_t ci = 0; hbuf[ci]; ci++) if (hbuf[ci] == '|') cols++;
                            float inner_w = w - 4.0f;
                            float cw_col = inner_w / (float)cols;
                            cz_gdip_fill_rect(&g_pv_gdip, gr, x + 2.0f, y + 2.0f, inner_w, rh, CZ_UI_ARGB(dark ? btnhv_rgb : btn_rgb));
                            for (int32_t ci = 0; ci < cols; ci++) {
                                const char *cp = NULL; int32_t cl = pv_split_get(hbuf, ci, &cp);
                                char cell[PV_TEXT_CAP]; pv_copy_cstr(cell, sizeof(cell), cp, (size_t)cl);
                                int wl = pv_utf8_to_wide(cell, wbuf, PV_TEXT_CAP);
                                cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, x + 6.0f + (float)ci * cw_col, y + 2.0f, cw_col - 8.0f, rh, 11.5f * dscale, 1, CZ_UI_ARGB(fg_rgb), 0);
                                if (ci > 0) cz_gdip_fill_rect(&g_pv_gdip, gr, x + 2.0f + (float)ci * cw_col, y + 2.0f, 1.0f, h - 4.0f, CZ_UI_ARGB(border_rgb));
                            }
                            const char *rp = nl0 ? (nl0 + 1) : NULL;
                            for (int32_t ri = 0; rp && ri < body_cnt && y + 2.0f + rh * (float)(ri + 1) < y + h - 3.0f; ri++) {
                                const char *nln = strchr(rp, '\n');
                                size_t rl = nln ? (size_t)(nln - rp) : strlen(rp);
                                char rbuf[PV_TEXT_CAP]; pv_copy_cstr(rbuf, sizeof(rbuf), rp, rl);
                                float ry = y + 2.0f + rh * (float)(ri + 1);
                                float rlh = (ry + rh > y + h - 2.0f) ? ((y + h - 2.0f) - ry) : rh;
                                uint32_t tc = fg_rgb;
                                if (ri == sel) {
                                    cz_gdip_fill_rect(&g_pv_gdip, gr, x + 2.0f, ry, inner_w, rlh, CZ_UI_ARGB(acc_rgb));
                                    tc = CZ_UI_ACCENT_TEXT;
                                } else if ((ri & 1) == 1) {
                                    cz_gdip_fill_rect(&g_pv_gdip, gr, x + 2.0f, ry, inner_w, rlh, CZ_UI_ARGB(dark ? 0x162033u : 0xF1F5F9u));
                                }
                                for (int32_t ci = 0; ci < cols; ci++) {
                                    const char *cp = NULL; int32_t cl = pv_split_get(rbuf, ci, &cp);
                                    char cell[PV_TEXT_CAP]; pv_copy_cstr(cell, sizeof(cell), cp, (size_t)cl);
                                    int wl = pv_utf8_to_wide(cell, wbuf, PV_TEXT_CAP);
                                    cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, x + 6.0f + (float)ci * cw_col, ry, cw_col - 8.0f, rlh, 11.5f * dscale, 0, CZ_UI_ARGB(tc), 0);
                                }
                                rp = nln ? (nln + 1) : NULL;
                            }
                        } else if (n->kind == PV_NODE_LIST) {
                            int32_t cnt = pv_split_cnt(n->text);
                            int32_t sel = pv_clamp(n->value, 0, cnt > 0 ? cnt - 1 : 0);
                            float rh = (float)CZ_UI_LIST_ROW_H;
                            for (int32_t li = 0; li < cnt && y + 3.0f + (float)li * rh < y + h - 3.0f; li++) {
                                float ly = y + 3.0f + (float)li * rh;
                                float lh = rh; if (ly + lh > y + h - 2.0f) lh = (y + h - 2.0f) - ly;
                                uint32_t tc = fg_rgb;
                                if (li == sel) {
                                    cz_gdip_round_rect(&g_pv_gdip, gr, x + 3.0f, ly, w - 6.0f, lh, 3.0f,
                                                       CZ_UI_ARGB(acc_rgb), 0u, 0.0f);
                                    tc = CZ_UI_ACCENT_TEXT;
                                }
                                const char *sp = NULL; int32_t sl = pv_split_get(n->text, li, &sp);
                                char tmp[PV_TEXT_CAP]; pv_copy_cstr(tmp, sizeof(tmp), sp, (size_t)sl);
                                int wl = pv_utf8_to_wide(tmp, wbuf, PV_TEXT_CAP);
                                cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, x + 10.0f, ly, w - 20.0f, lh, 12.0f * dscale, 0, CZ_UI_ARGB(tc), 0);
                            }
                        } else {
                            int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
                            cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, x + 8.0f, y + 6.0f, w - 16.0f, h - 10.0f, 12.0f * dscale, 0, CZ_UI_ARGB(fg_rgb), 2);
                        }
                    } else if (n->kind == PV_NODE_TAB) {
                        int32_t cnt = pv_split_cnt(n->text);
                        int32_t sel = pv_clamp(n->value, 0, cnt > 0 ? cnt - 1 : 0);
                        float tw = w / (float)(cnt > 0 ? cnt : 1);
                        for (int32_t ti = 0; ti < cnt; ti++) {
                            float tx = x + (float)ti * tw;
                            float cwt = (ti == cnt - 1) ? ((x + w) - tx) : tw;
                            uint32_t tf = (ti == sel) ? tabact_rgb : tabidl_rgb;
                            cz_gdip_fill_rect(&g_pv_gdip, gr, tx, y, cwt, h, CZ_UI_ARGB(tf));
                            if (ti == sel) cz_gdip_fill_rect(&g_pv_gdip, gr, tx, y + h - 2.5f, cwt, 2.5f, CZ_UI_ARGB(acc_rgb));
                            const char *sp = NULL; int32_t sl = pv_split_get(n->text, ti, &sp);
                            char tmp[PV_TEXT_CAP]; pv_copy_cstr(tmp, sizeof(tmp), sp, (size_t)sl);
                            int wl = pv_utf8_to_wide(tmp, wbuf, PV_TEXT_CAP);
                            cz_gdip_text(&g_pv_gdip, gr, wbuf, wl, tx + 4.0f, y, cwt - 8.0f, h, 12.0f * dscale, (ti == sel), CZ_UI_ARGB(fg_rgb), 1);
                        }
                    }
                }
            }
            g_pv_gdip.delete_graphics(gr);
            if (memdc && membmp) {
                BitBlt(hdc, 0, 0, cw, ch, memdc, 0, 0, SRCCOPY);
                SelectObject(memdc, oldbmp); DeleteObject(membmp); DeleteDC(memdc);
            }
            EndPaint(hwnd, &ps);
            return;
        }
    }

    /* Classic GDI fallback (only if gdiplus.dll unavailable) */
    HBRUSH bg_b = CreateSolidBrush(CZ_UI_CREF(bg_rgb));
    FillRect(dst, &client, bg_b);
    DeleteObject(bg_b);
    if (memdc && membmp) {
        BitBlt(hdc, 0, 0, cw, ch, memdc, 0, 0, SRCCOPY);
        SelectObject(memdc, oldbmp); DeleteObject(membmp); DeleteDC(memdc);
    }
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK pv_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PvCtx *ctx = g_pv;
    switch (msg) {
        case WM_TIMER:
            if (wp == PV_TIMER_ID) pv_check_hot_reload(ctx);
            else if (wp == 2 && ctx->prog && ctx->prog->on_timer_fn_idx >= 0) {
                vm_exec_func(ctx, (uint32_t)ctx->prog->on_timer_fn_idx, NULL, 0, NULL, 0);
                if (ctx->prog->exit_requested) PostQuitMessage(ctx->prog->exit_code);
            }
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_F5) { pv_try_reload(ctx); return 0; }
            if (wp == VK_TAB && ctx->prog && ctx->prog->node_count > 0) {
                int32_t n = (int32_t)ctx->prog->node_count;
                int32_t delta = (GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1;
                for (int32_t step = 1; step <= n; step++) {
                    int32_t idx = ctx->focus_idx < 0
                        ? (delta > 0 ? (step - 1) : (n - step))
                        : (ctx->focus_idx + delta * step) % n;
                    if (idx < 0) idx += n;
                    int32_t k = ctx->prog->nodes[idx].kind;
                    if (k == PV_NODE_BUTTON || k == PV_NODE_INPUT || k == PV_NODE_CHECKBOX ||
                        k == PV_NODE_SLIDER || k == PV_NODE_TEXTAREA || k == PV_NODE_TAB || k == PV_NODE_LIST || k == PV_NODE_TABLE) {
                        int32_t old = ctx->focus_idx;
                        ctx->focus_idx = idx;
                        if (old >= 0) InvalidateRect(hwnd, &ctx->prog->nodes[old].rect, FALSE);
                        InvalidateRect(hwnd, &ctx->prog->nodes[idx].rect, FALSE);
                        break;
                    }
                }
                return 0;
            }
            if (ctx->focus_idx >= 0 && ctx->prog) {
                PvNode *ln = &ctx->prog->nodes[ctx->focus_idx];
                int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if ((ln->kind == PV_NODE_INPUT || ln->kind == PV_NODE_TEXTAREA) && ctrl) {
                    if ((wp == 'C' || wp == 'X') && OpenClipboard(hwnd)) {
                        EmptyClipboard();
                        wchar_t wt[PV_TEXT_CAP + 2];
                        int wl = MultiByteToWideChar(CP_UTF8, 0, ln->text, -1, wt, PV_TEXT_CAP);
                        if (wl > 0) {
                            HGLOBAL gm = GlobalAlloc(GMEM_MOVEABLE, (size_t)wl * sizeof(wchar_t));
                            if (gm) {
                                void *dst = GlobalLock(gm);
                                if (dst) { memcpy(dst, wt, (size_t)wl * sizeof(wchar_t)); GlobalUnlock(gm); SetClipboardData(CF_UNICODETEXT, gm); }
                                else GlobalFree(gm);
                            }
                        }
                        CloseClipboard();
                        if (wp == 'X') { ln->text[0] = '\0'; InvalidateRect(hwnd, &ln->rect, FALSE); }
                    } else if (wp == 'V' && OpenClipboard(hwnd)) {
                        HANDLE h = GetClipboardData(CF_UNICODETEXT);
                        if (h) {
                            const wchar_t *ws = (const wchar_t *)GlobalLock(h);
                            if (ws) {
                                char tmp[PV_TEXT_CAP];
                                int nb = WideCharToMultiByte(CP_UTF8, 0, ws, -1, tmp, PV_TEXT_CAP, NULL, NULL);
                                GlobalUnlock(h);
                                size_t bl = strlen(ln->text);
                                for (int i = 0; i < nb - 1 && bl + 1u < PV_TEXT_CAP; i++) {
                                    if (tmp[i] == '\r' || (tmp[i] == '\n' && ln->kind == PV_NODE_INPUT)) continue;
                                    ln->text[bl++] = tmp[i];
                                }
                                ln->text[bl] = '\0';
                                InvalidateRect(hwnd, &ln->rect, FALSE);
                            }
                        }
                        CloseClipboard();
                    } else if (wp == VK_BACK) {
                        ln->text[0] = '\0';
                        InvalidateRect(hwnd, &ln->rect, FALSE);
                    }
                    return 0;
                }
                if (ln->kind == PV_NODE_BUTTON && (wp == VK_RETURN || wp == VK_SPACE)) {
                    if (ln->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)ln->event_fn_idx, NULL, 0, NULL, 0);
                } else if (ln->kind == PV_NODE_CHECKBOX && (wp == VK_RETURN || wp == VK_SPACE)) {
                    ln->checked = ln->checked ? 0 : 1;
                    InvalidateRect(hwnd, &ln->rect, FALSE);
                    if (ln->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)ln->event_fn_idx, NULL, 0, NULL, 0);
                } else if (ln->kind == PV_NODE_SLIDER && (wp == VK_LEFT || wp == VK_RIGHT)) {
                    ln->value = pv_clamp(ln->value + (wp == VK_RIGHT ? 5 : -5), 0, 100);
                    InvalidateRect(hwnd, &ln->rect, FALSE);
                    if (ln->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)ln->event_fn_idx, NULL, 0, NULL, 0);
                } else if (ln->kind == PV_NODE_TAB && (wp == VK_LEFT || wp == VK_RIGHT)) {
                    int32_t cnt = pv_split_cnt(ln->text);
                    ln->value = pv_clamp(ln->value + (wp == VK_RIGHT ? 1 : -1), 0, cnt > 0 ? cnt - 1 : 0);
                    InvalidateRect(hwnd, &ln->rect, FALSE);
                    if (ln->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)ln->event_fn_idx, NULL, 0, NULL, 0);
                } else if (ln->kind == PV_NODE_LIST || ln->kind == PV_NODE_TABLE) {
                    int32_t cnt = (ln->kind == PV_NODE_TABLE) ? 0 : pv_split_cnt(ln->text);
                    if (ln->kind == PV_NODE_TABLE) {
                        for (size_t si = 0; ln->text[si]; si++) if (ln->text[si] == '\n') cnt++;
                    }
                    if (wp == VK_UP && ln->value > 0) ln->value--;
                    else if (wp == VK_DOWN && ln->value + 1 < cnt) ln->value++;
                    else return 0;
                    InvalidateRect(hwnd, &ln->rect, FALSE);
                    if (ln->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)ln->event_fn_idx, NULL, 0, NULL, 0);
                }
            }
            return 0;
        case WM_SIZE:
            pv_relayout(ctx);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_PAINT:
            pv_paint(ctx, hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            if (ctx->drag_slider >= 0 && ctx->prog) {
                RECT r = ctx->prog->nodes[ctx->drag_slider].rect;
                int32_t tw = (r.right - r.left) - 12;
                int x = (int)(short)LOWORD(lp);
                ctx->prog->nodes[ctx->drag_slider].value = tw > 0 ? pv_clamp(((x - (r.left + 6)) * 100) / tw, 0, 100) : 0;
                InvalidateRect(hwnd, &r, FALSE);
                return 0;
            }
            if (!ctx->tracking_mouse) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                ctx->tracking_mouse = 1;
            }
            int32_t hit = pv_hit_interactive(ctx, (int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
            if (hit != ctx->hover_idx) {
                int32_t old = ctx->hover_idx;
                ctx->hover_idx = hit;
                if (old >= 0) InvalidateRect(hwnd, &ctx->prog->nodes[old].rect, FALSE);
                if (hit >= 0) InvalidateRect(hwnd, &ctx->prog->nodes[hit].rect, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            ctx->tracking_mouse = 0;
            if (ctx->hover_idx >= 0) {
                int32_t old = ctx->hover_idx;
                ctx->hover_idx = -1;
                InvalidateRect(hwnd, &ctx->prog->nodes[old].rect, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            int x = (int)(short)LOWORD(lp), y = (int)(short)HIWORD(lp);
            int32_t hit = pv_hit_interactive(ctx, x, y);
            int32_t old_f = ctx->focus_idx;
            ctx->focus_idx = (hit >= 0 && (ctx->prog->nodes[hit].kind == PV_NODE_INPUT ||
                                           ctx->prog->nodes[hit].kind == PV_NODE_TEXTAREA ||
                                           ctx->prog->nodes[hit].kind == PV_NODE_LIST ||
                                           ctx->prog->nodes[hit].kind == PV_NODE_TABLE)) ? hit : -1;
            if (old_f != ctx->focus_idx) {
                if (old_f >= 0) InvalidateRect(hwnd, &ctx->prog->nodes[old_f].rect, FALSE);
                if (ctx->focus_idx >= 0) InvalidateRect(hwnd, &ctx->prog->nodes[ctx->focus_idx].rect, FALSE);
            }
            if (hit >= 0) {
                PvNode *hn = &ctx->prog->nodes[hit];
                if (hn->kind == PV_NODE_SLIDER) {
                    ctx->drag_slider = hit; SetCapture(hwnd);
                    int32_t tw = (hn->rect.right - hn->rect.left) - 12;
                    hn->value = tw > 0 ? pv_clamp(((x - (hn->rect.left + 6)) * 100) / tw, 0, 100) : 0;
                    InvalidateRect(hwnd, &hn->rect, FALSE);
                } else if (hn->kind == PV_NODE_TAB) {
                    int32_t cnt = pv_split_cnt(hn->text), w = hn->rect.right - hn->rect.left;
                    if (w > 0 && cnt > 0) hn->value = pv_clamp(((x - hn->rect.left) * cnt) / w, 0, cnt - 1);
                    InvalidateRect(hwnd, &hn->rect, FALSE);
                    if (hn->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)hn->event_fn_idx, NULL, 0, NULL, 0);
                } else if (hn->kind == PV_NODE_TABLE) {
                    int32_t body_cnt = 0;
                    for (size_t si = 0; hn->text[si]; si++) if (hn->text[si] == '\n') body_cnt++;
                    if (y > hn->rect.top + 2 + CZ_UI_LIST_ROW_H && body_cnt > 0) {
                        hn->value = pv_clamp((y - hn->rect.top - 2 - CZ_UI_LIST_ROW_H) / CZ_UI_LIST_ROW_H, 0, body_cnt - 1);
                        InvalidateRect(hwnd, &hn->rect, FALSE);
                        if (hn->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)hn->event_fn_idx, NULL, 0, NULL, 0);
                    }
                } else if (hn->kind == PV_NODE_LIST) {
                    int32_t cnt = pv_split_cnt(hn->text);
                    hn->value = pv_clamp((y - hn->rect.top - 3) / CZ_UI_LIST_ROW_H, 0, cnt > 0 ? cnt - 1 : 0);
                    InvalidateRect(hwnd, &hn->rect, FALSE);
                    if (hn->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)hn->event_fn_idx, NULL, 0, NULL, 0);
                } else if (hn->kind == PV_NODE_BUTTON || hn->kind == PV_NODE_CHECKBOX) {
                    ctx->press_idx = hit; SetCapture(hwnd);
                    InvalidateRect(hwnd, &hn->rect, FALSE);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (ctx->drag_slider >= 0 && ctx->prog) {
                int32_t si = ctx->drag_slider; ctx->drag_slider = -1; ReleaseCapture();
                InvalidateRect(hwnd, &ctx->prog->nodes[si].rect, FALSE);
                if (ctx->prog->nodes[si].event_fn_idx >= 0)
                    vm_exec_func(ctx, (uint32_t)ctx->prog->nodes[si].event_fn_idx, NULL, 0, NULL, 0);
                return 0;
            }
            int32_t pressed = ctx->press_idx;
            ctx->press_idx = -1;
            ReleaseCapture();
            if (pressed >= 0 && ctx->prog) {
                InvalidateRect(hwnd, &ctx->prog->nodes[pressed].rect, FALSE);
                int32_t hit = pv_hit_interactive(ctx, (int)(short)LOWORD(lp), (int)(short)HIWORD(lp));
                if (hit == pressed) {
                    if (ctx->prog->nodes[pressed].kind == PV_NODE_CHECKBOX) {
                        ctx->prog->nodes[pressed].checked = ctx->prog->nodes[pressed].checked ? 0 : 1;
                        InvalidateRect(hwnd, &ctx->prog->nodes[pressed].rect, FALSE);
                    }
                    if (ctx->prog->nodes[pressed].event_fn_idx >= 0) {
                        vm_exec_func(ctx, (uint32_t)ctx->prog->nodes[pressed].event_fn_idx, NULL, 0, NULL, 0);
                        if (ctx->prog->exit_requested) PostQuitMessage(ctx->prog->exit_code);
                    }
                }
            }
            return 0;
        }
        case WM_CHAR:
            if (ctx->focus_idx >= 0 && ctx->prog &&
                (ctx->prog->nodes[ctx->focus_idx].kind == PV_NODE_INPUT ||
                 ctx->prog->nodes[ctx->focus_idx].kind == PV_NODE_TEXTAREA)) {
                char *buf = ctx->prog->nodes[ctx->focus_idx].text;
                size_t len = strlen(buf);
                unsigned int ch = (unsigned int)wp;
                if (ch == 8u) {
                    while (len > 0 && (((unsigned char)buf[len - 1u]) & 0xC0u) == 0x80u) len--;
                    if (len > 0) len--;
                    buf[len] = '\0';
                    InvalidateRect(hwnd, &ctx->prog->nodes[ctx->focus_idx].rect, FALSE);
                } else if (ch == 13u && ctx->prog->nodes[ctx->focus_idx].kind == PV_NODE_TEXTAREA && len + 1u < PV_TEXT_CAP) {
                    buf[len++] = '\n'; buf[len] = '\0';
                    InvalidateRect(hwnd, &ctx->prog->nodes[ctx->focus_idx].rect, FALSE);
                } else if (ch >= 32u && ch < 127u && len + 1u < PV_TEXT_CAP) {
                    buf[len++] = (char)ch;
                    buf[len] = '\0';
                    InvalidateRect(hwnd, &ctx->prog->nodes[ctx->focus_idx].rect, FALSE);
                }
            }
            return 0;
        case WM_CLOSE:
            if (ctx->prog && !(cz_win_effective_flags(ctx->prog->win_flags) & CZ_WF_CLOSE)) return 0;
            break;
        case WM_DESTROY:
            KillTimer(hwnd, PV_TIMER_ID);
            KillTimer(hwnd, 2);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int driver_preview(const BuildOptions *opts, const char *input_path) {
    DiagList diags;
    diag_init(&diags);
    PvProgram *prog = pv_load_program(input_path, opts->opt_level, &diags);
    if (!prog) {
        StrBuf sb;
        strbuf_init(&sb);
        diag_format_all(&diags, &sb);
        if (sb.data) fputs(sb.data, stderr);
        strbuf_destroy(&sb);
        diag_destroy(&diags);
        return 1;
    }
    diag_destroy(&diags);

    PvCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.opts = opts;
    pv_copy_cstr(ctx.input_path, sizeof(ctx.input_path), input_path, strlen(input_path));
    ctx.prog = prog;
    ctx.hover_idx = -1;
    ctx.press_idx = -1;
    ctx.focus_idx = -1;
    ctx.drag_slider = -1;
    g_pv = &ctx;

    /* Pure CLI mode (no *.czi): execute fn main() directly in memory with live Win32 FFI! */
    if (!prog->has_ui) {
        uint64_t rv = vm_exec_func(&ctx, (uint32_t)prog->ir.main_func_index, NULL, 0, NULL, 0);
        int rc = prog->exit_requested ? prog->exit_code : (int)(int32_t)rv;
        pv_program_destroy(prog);
        g_pv = NULL;
        return rc;
    }

    if (opts->headless_test) {
        if (prog->on_load_fn_idx >= 0) vm_exec_func(&ctx, (uint32_t)prog->on_load_fn_idx, NULL, 0, NULL, 0);
        if (prog->on_timer_fn_idx >= 0) vm_exec_func(&ctx, (uint32_t)prog->on_timer_fn_idx, NULL, 0, NULL, 0);
        int32_t fired = 0;
        for (int32_t i = 0; i < prog->node_count; i++) {
            int32_t k = prog->nodes[i].kind;
            if ((k == PV_NODE_BUTTON || k == PV_NODE_CHECKBOX) && prog->nodes[i].event_fn_idx >= 0) {
                if (k == PV_NODE_CHECKBOX) prog->nodes[i].checked = prog->nodes[i].checked ? 0 : 1;
                vm_exec_func(&ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                fired++;
            }
        }
        for (int32_t i = 0; i < prog->node_count; i++) {
            if (prog->nodes[i].id_name[0] != '\0') {
                printf("PREVIEW_WIDGET:%s=%s\n", prog->nodes[i].id_name, prog->nodes[i].text);
                int32_t k = prog->nodes[i].kind;
                if (k == PV_NODE_PROGRESS || k == PV_NODE_SLIDER || k == PV_NODE_TAB || k == PV_NODE_LIST || k == PV_NODE_TABLE) {
                    printf("PREVIEW_VAL:%s=%d\n", prog->nodes[i].id_name, prog->nodes[i].value);
                }
            }
        }
        printf("PREVIEW_OK:nodes=%d,handlers=%d\n", prog->node_count, fired);
        int rc = prog->exit_requested ? prog->exit_code : 0;
        pv_program_destroy(prog);
        g_pv = NULL;
        return rc;
    }

    cz_dpi_enable_win7();
    HINSTANCE hinst = GetModuleHandleW(NULL);
    HICON hicon = NULL;
    {
        uint32_t px[32 * 32];
        cz_ui_fill_default_icon32(px);
        BITMAPINFO bi;
        memset(&bi, 0, sizeof(bi));
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = 32;
        bi.bmiHeader.biHeight = -32;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        uint32_t *bits = NULL;
        HBITMAP hcol = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
        if (hcol && bits) {
            uint8_t mb[32 * 4];
            for (int y = 0; y < 32; y++) {
                uint32_t m = 0u;
                for (int x = 0; x < 32; x++) {
                    bits[y * 32 + x] = px[y * 32 + x];
                    if ((px[y * 32 + x] >> 24) == 0u) m |= (1u << (31 - x));
                }
                mb[y * 4 + 0] = (uint8_t)((m >> 24) & 0xFFu);
                mb[y * 4 + 1] = (uint8_t)((m >> 16) & 0xFFu);
                mb[y * 4 + 2] = (uint8_t)((m >> 8) & 0xFFu);
                mb[y * 4 + 3] = (uint8_t)(m & 0xFFu);
            }
            HBITMAP hmsk = CreateBitmap(32, 32, 1, 1, mb);
            ICONINFO ii = { TRUE, 0, 0, hmsk, hcol };
            if (hmsk) { hicon = CreateIconIndirect(&ii); DeleteObject(hmsk); }
        }
        if (hcol) DeleteObject(hcol);
    }
    unsigned int pv_style = WS_OVERLAPPEDWINDOW, pv_exstyle = 0u, pv_cls_extra = 0u;
    cz_win_to_win32_styles(prog->win_flags, &pv_style, &pv_exstyle, &pv_cls_extra);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | pv_cls_extra;
    wc.lpfnWndProc = pv_wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = hicon;
    wc.hIconSm = hicon;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"CzLangLivePreviewWindow";
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, prog->width, prog->height };
    AdjustWindowRectEx(&wr, (DWORD)pv_style, FALSE, (DWORD)pv_exstyle);
    ctx.hwnd = CreateWindowExW(
        (DWORD)pv_exstyle, L"CzLangLivePreviewWindow", L"Cz-lang Live Preview", (DWORD)pv_style,
        CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
        NULL, NULL, hinst, NULL
    );
    if (!ctx.hwnd) {
        if (hicon) DestroyIcon(hicon);
        pv_program_destroy(prog);
        g_pv = NULL;
        return 2;
    }
    if (!(cz_win_effective_flags(prog->win_flags) & CZ_WF_CLOSE)) {
        HMENU sm = GetSystemMenu(ctx.hwnd, FALSE);
        if (sm) EnableMenuItem(sm, SC_CLOSE, MF_BYCOMMAND | MF_GRAYED);
    }
    if (hicon) {
        SendMessageW(ctx.hwnd, WM_SETICON, ICON_BIG, (LPARAM)hicon);
        SendMessageW(ctx.hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hicon);
    }

    pv_relayout(&ctx);
    if (prog->on_load_fn_idx >= 0) vm_exec_func(&ctx, (uint32_t)prog->on_load_fn_idx, NULL, 0, NULL, 0);
    pv_update_title(&ctx);
    SetTimer(ctx.hwnd, PV_TIMER_ID, PV_POLL_MS, NULL);
    if (prog->on_timer_fn_idx >= 0) SetTimer(ctx.hwnd, 2, (UINT)(prog->tick_ms >= 16 ? prog->tick_ms : 250), NULL);
    ShowWindow(ctx.hwnd, SW_SHOW);
    UpdateWindow(ctx.hwnd);
    fprintf(stderr, "[cz preview] live preview + FFI aktif (tanpa compile ke .exe, auto hot-reload / F5): %s\n", input_path);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    int rc = ctx.prog ? ctx.prog->exit_code : 0;
    pv_program_destroy(ctx.prog);
    g_pv = NULL;
    return rc;
}

#endif
