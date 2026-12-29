#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "embedded_std.h"
#include "preview.h"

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

#define PV_TEXT_CAP      512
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
        raw = (char *)malloc(emb->len + 1u);
        if (raw) { memcpy(raw, emb->data, emb->len); raw[emb->len] = '\0'; len = emb->len; }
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
                break;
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
             k == PV_NODE_SLIDER || k == PV_NODE_TEXTAREA || k == PV_NODE_TAB || k == PV_NODE_LIST) &&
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
    const PvProgram *p = ctx->prog;
    int dark = p ? p->dark_theme : 1;

    COLORREF bg_col     = dark ? RGB(15, 23, 42)    : RGB(248, 250, 252);
    COLORREF fg_col     = dark ? RGB(248, 250, 252) : RGB(15, 23, 42);
    COLORREF btn_bg     = dark ? RGB(30, 41, 59)    : RGB(226, 232, 240);
    COLORREF btn_hover  = dark ? RGB(51, 65, 85)    : RGB(203, 213, 225);
    COLORREF btn_press  = RGB(37, 99, 235);
    COLORREF btn_border = dark ? RGB(71, 85, 105)   : RGB(148, 163, 184);

    HBRUSH bg_b = CreateSolidBrush(bg_col);
    FillRect(hdc, &client, bg_b);
    DeleteObject(bg_b);
    if (!p) { EndPaint(hwnd, &ps); return; }

    SetBkMode(hdc, TRANSPARENT);
    int dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    if (dpi_y <= 0) dpi_y = 96;

    for (int32_t i = 0; i < p->node_count; i++) {
        const PvNode *n = &p->nodes[i];
        RECT r = n->rect;
        if (n->kind == PV_NODE_LABEL) {
            int32_t fs = n->font_size > 0 ? n->font_size : 14;
            HFONT font = CreateFontW(-MulDiv(fs, dpi_y, 72), 0, 0, 0, n->font_bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            COLORREF tc = (n->color_rgb != 0xFFFFFFFFu)
                ? RGB((n->color_rgb >> 16) & 0xFFu, (n->color_rgb >> 8) & 0xFFu, n->color_rgb & 0xFFu)
                : fg_col;
            SetTextColor(hdc, tc);
            HBRUSH lbg = CreateSolidBrush(bg_col);
            FillRect(hdc, &r, lbg);
            DeleteObject(lbg);
            wchar_t wbuf[PV_TEXT_CAP];
            int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
            DrawTextW(hdc, wbuf, wl, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(hdc, oldf); DeleteObject(font);
        } else if (n->kind == PV_NODE_BUTTON) {
            COLORREF fill = btn_bg, text_c = fg_col;
            if (i == ctx->press_idx) { fill = btn_press; text_c = RGB(255, 255, 255); }
            else if (i == ctx->hover_idx) { fill = btn_hover; }
            HBRUSH bb = CreateSolidBrush(fill);
            HPEN bp = CreatePen(PS_SOLID, 1, (i == ctx->press_idx) ? btn_press : btn_border);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, bb);
            HPEN op = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top, r.right, r.bottom, 8, 8);
            SelectObject(hdc, ob); SelectObject(hdc, op);
            DeleteObject(bb); DeleteObject(bp);
            HFONT font = CreateFontW(-MulDiv(12, dpi_y, 72), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            SetTextColor(hdc, text_c);
            wchar_t wbuf[PV_TEXT_CAP];
            int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
            DrawTextW(hdc, wbuf, wl, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, oldf); DeleteObject(font);
        } else if (n->kind == PV_NODE_INPUT) {
            COLORREF fill = dark ? RGB(15, 23, 42) : RGB(255, 255, 255);
            COLORREF border = (i == ctx->focus_idx) ? btn_press : btn_border;
            HBRUSH bb = CreateSolidBrush(fill);
            HPEN bp = CreatePen(PS_SOLID, (i == ctx->focus_idx) ? 2 : 1, border);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, bb);
            HPEN op = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top, r.right, r.bottom, 6, 6);
            SelectObject(hdc, ob); SelectObject(hdc, op);
            DeleteObject(bb); DeleteObject(bp);
            RECT tr = r; tr.left += 10; tr.right -= 10;
            HFONT font = CreateFontW(-MulDiv(12, dpi_y, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            SetTextColor(hdc, fg_col);
            wchar_t wbuf[PV_TEXT_CAP + 2];
            int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
            if (i == ctx->focus_idx && wl < PV_TEXT_CAP) { wbuf[wl++] = L'|'; wbuf[wl] = 0; }
            DrawTextW(hdc, wbuf, wl, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(hdc, oldf); DeleteObject(font);
        } else if (n->kind == PV_NODE_CHECKBOX) {
            HBRUSH lbg = CreateSolidBrush(bg_col);
            FillRect(hdc, &r, lbg);
            DeleteObject(lbg);
            int cy = (r.top + r.bottom) / 2;
            RECT box = { r.left + 2, cy - 9, r.left + 20, cy + 9 };
            COLORREF fill = n->checked ? btn_press : (dark ? RGB(30, 41, 59) : RGB(255, 255, 255));
            HBRUSH cb = CreateSolidBrush(fill);
            HPEN cp = CreatePen(PS_SOLID, 1, n->checked ? btn_press : btn_border);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, cb);
            HPEN op = (HPEN)SelectObject(hdc, cp);
            RoundRect(hdc, box.left, box.top, box.right, box.bottom, 4, 4);
            SelectObject(hdc, ob); SelectObject(hdc, op);
            DeleteObject(cb); DeleteObject(cp);
            if (n->checked) {
                HPEN kp = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
                HPEN okp = (HPEN)SelectObject(hdc, kp);
                MoveToEx(hdc, box.left + 4, box.top + 9, NULL);
                LineTo(hdc, box.left + 8, box.top + 13);
                LineTo(hdc, box.left + 14, box.top + 5);
                SelectObject(hdc, okp); DeleteObject(kp);
            }
            RECT tr = r; tr.left += 28;
            HFONT font = CreateFontW(-MulDiv(12, dpi_y, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            SetTextColor(hdc, fg_col);
            wchar_t wbuf[PV_TEXT_CAP];
            int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
            DrawTextW(hdc, wbuf, wl, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(hdc, oldf); DeleteObject(font);
        } else if (n->kind == PV_NODE_PROGRESS) {
            int32_t pct = pv_clamp(n->value, 0, 100);
            HBRUSH tb = CreateSolidBrush(dark ? RGB(30, 41, 59) : RGB(226, 232, 240));
            HBRUSH fb = CreateSolidBrush(btn_press);
            RECT tr = { r.left, r.top + 3, r.right, r.bottom - 3 };
            FillRect(hdc, &tr, tb);
            int32_t fw = ((tr.right - tr.left - 4) * pct) / 100;
            if (fw > 0) { RECT fr = { tr.left + 2, tr.top + 2, tr.left + 2 + fw, tr.bottom - 2 }; FillRect(hdc, &fr, fb); }
            DeleteObject(tb); DeleteObject(fb);
        } else if (n->kind == PV_NODE_SLIDER) {
            int32_t pct = pv_clamp(n->value, 0, 100);
            int32_t cy = (r.top + r.bottom) / 2;
            RECT tr = { r.left + 6, cy - 3, r.right - 6, cy + 3 };
            HBRUSH tb = CreateSolidBrush(dark ? RGB(51, 65, 85) : RGB(203, 213, 225));
            HBRUSH ab = CreateSolidBrush(btn_press);
            FillRect(hdc, &tr, tb);
            int32_t kx = tr.left + ((tr.right - tr.left) * pct) / 100;
            RECT ar = { tr.left, tr.top, kx, tr.bottom };
            FillRect(hdc, &ar, ab);
            Ellipse(hdc, kx - 7, cy - 7, kx + 7, cy + 7);
            DeleteObject(tb); DeleteObject(ab);
        } else if (n->kind == PV_NODE_TEXTAREA || n->kind == PV_NODE_LIST) {
            HBRUSH bgb = CreateSolidBrush(dark ? RGB(15, 23, 42) : RGB(255, 255, 255));
            HPEN bp = CreatePen(PS_SOLID, 1, (i == ctx->focus_idx) ? btn_press : btn_border);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, bgb); HPEN op = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top, r.right, r.bottom, 4, 4);
            SelectObject(hdc, ob); SelectObject(hdc, op);
            HFONT font = CreateFontW(-MulDiv(11, dpi_y, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            if (n->kind == PV_NODE_LIST) {
                int32_t cnt = pv_split_cnt(n->text);
                int32_t sel = pv_clamp(n->value, 0, cnt > 0 ? cnt - 1 : 0);
                for (int32_t li = 0; li < cnt && r.top + 3 + li * 20 < r.bottom - 3; li++) {
                    RECT lr = { r.left + 3, r.top + 3 + li * 20, r.right - 3, r.top + 3 + (li + 1) * 20 };
                    if (lr.bottom > r.bottom - 2) lr.bottom = r.bottom - 2;
                    if (li == sel) {
                        HBRUSH sb = CreateSolidBrush(btn_press); FillRect(hdc, &lr, sb); DeleteObject(sb);
                        SetTextColor(hdc, RGB(255, 255, 255));
                    } else {
                        SetTextColor(hdc, fg_col);
                    }
                    const char *sp = NULL; int32_t sl = pv_split_get(n->text, li, &sp);
                    char tmp[PV_TEXT_CAP]; pv_copy_cstr(tmp, sizeof(tmp), sp, (size_t)sl);
                    RECT tr = { lr.left + 6, lr.top, lr.right - 4, lr.bottom };
                    wchar_t wbuf[PV_TEXT_CAP]; int wl = pv_utf8_to_wide(tmp, wbuf, PV_TEXT_CAP);
                    DrawTextW(hdc, wbuf, wl, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
            } else {
                RECT tr = { r.left + 8, r.top + 5, r.right - 8, r.bottom - 4 };
                SetTextColor(hdc, fg_col);
                wchar_t wbuf[PV_TEXT_CAP]; int wl = pv_utf8_to_wide(n->text, wbuf, PV_TEXT_CAP);
                DrawTextW(hdc, wbuf, wl, &tr, DT_LEFT | DT_TOP | DT_WORDBREAK);
            }
            SelectObject(hdc, oldf); DeleteObject(font);
            DeleteObject(bgb); DeleteObject(bp);
        } else if (n->kind == PV_NODE_TAB) {
            int32_t cnt = pv_split_cnt(n->text);
            int32_t sel = pv_clamp(n->value, 0, cnt > 0 ? cnt - 1 : 0);
            int32_t tw = (r.right - r.left) / (cnt > 0 ? cnt : 1);
            HFONT font = CreateFontW(-MulDiv(11, dpi_y, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            for (int32_t ti = 0; ti < cnt; ti++) {
                RECT tr = { r.left + ti * tw, r.top, (ti == cnt - 1) ? r.right : (r.left + (ti + 1) * tw), r.bottom };
                HBRUSH tb = CreateSolidBrush((ti == sel) ? (dark ? RGB(30, 58, 138) : RGB(219, 234, 254)) : (dark ? RGB(30, 41, 59) : RGB(241, 245, 249)));
                FillRect(hdc, &tr, tb); DeleteObject(tb);
                if (ti == sel) {
                    HBRUSH ab = CreateSolidBrush(btn_press);
                    RECT ul = { tr.left, tr.bottom - 2, tr.right, tr.bottom }; FillRect(hdc, &ul, ab); DeleteObject(ab);
                }
                const char *sp = NULL; int32_t sl = pv_split_get(n->text, ti, &sp);
                char tmp[PV_TEXT_CAP]; pv_copy_cstr(tmp, sizeof(tmp), sp, (size_t)sl);
                SetTextColor(hdc, fg_col);
                wchar_t wbuf[PV_TEXT_CAP]; int wl = pv_utf8_to_wide(tmp, wbuf, PV_TEXT_CAP);
                DrawTextW(hdc, wbuf, wl, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            SelectObject(hdc, oldf); DeleteObject(font);
        }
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
            if (wp == VK_F5) pv_try_reload(ctx);
            else if (ctx->focus_idx >= 0 && ctx->prog && ctx->prog->nodes[ctx->focus_idx].kind == PV_NODE_LIST) {
                PvNode *ln = &ctx->prog->nodes[ctx->focus_idx];
                int32_t cnt = pv_split_cnt(ln->text);
                if (wp == VK_UP && ln->value > 0) ln->value--;
                else if (wp == VK_DOWN && ln->value + 1 < cnt) ln->value++;
                else return 0;
                InvalidateRect(hwnd, &ln->rect, FALSE);
                if (ln->event_fn_idx >= 0) vm_exec_func(ctx, (uint32_t)ln->event_fn_idx, NULL, 0, NULL, 0);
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
                                           ctx->prog->nodes[hit].kind == PV_NODE_LIST)) ? hit : -1;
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
                } else if (hn->kind == PV_NODE_LIST) {
                    int32_t cnt = pv_split_cnt(hn->text);
                    hn->value = pv_clamp((y - hn->rect.top - 3) / 20, 0, cnt > 0 ? cnt - 1 : 0);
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
                if (k == PV_NODE_PROGRESS || k == PV_NODE_SLIDER || k == PV_NODE_TAB || k == PV_NODE_LIST) {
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

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = pv_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"CzLangLivePreviewWindow";
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, prog->width, prog->height };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    ctx.hwnd = CreateWindowExW(
        0, L"CzLangLivePreviewWindow", L"Cz-lang Live Preview", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
        NULL, NULL, hinst, NULL
    );
    if (!ctx.hwnd) {
        pv_program_destroy(prog);
        g_pv = NULL;
        return 2;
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

#else
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* Portable Linux Live Previewer: full IR VM + raw syscall shim + zero-libX11 X11 GUI + --headless-test. */
#define LP_COL      1
#define LP_ROW      2
#define LP_LABEL    3
#define LP_BUTTON   4
#define LP_INPUT    5
#define LP_CHECKBOX 6
#define LP_PROGRESS 7
#define LP_SLIDER   8
#define LP_TEXTAREA 9
#define LP_TAB      10
#define LP_LIST     11
#define LP_TEXT_CAP 512

typedef struct LpRect { int32_t left, top, right, bottom; } LpRect;
typedef struct LpNode {
    int32_t kind, parent_idx, widget_id, padding, gap, font_size, font_bold, checked, value;
    uint32_t color_rgb;
    int32_t event_fn_idx;
    char id_name[64];
    char text[LP_TEXT_CAP];
    LpRect rect;
} LpNode;

typedef struct LpFile { char *path; char *src; } LpFile;
typedef struct LpProg {
    Arena arena;
    LpFile *files; size_t file_count, file_cap;
    SemaResult sema;
    IrModule ir;
    CziDoc ui_doc;
    bool has_ui;
    char title[LP_TEXT_CAP];
    int32_t width, height, dark_theme, on_load_fn_idx, on_timer_fn_idx, tick_ms;
    LpNode *nodes; int32_t node_count, node_cap;
    uint8_t *global_mem; size_t *global_offs;
    char *fmt_buf; size_t fmt_pos, fmt_cap;
    bool exit_requested; int exit_code;
} LpProg;

typedef struct LpCtx {
    LpProg *prog;
    int fd;
    uint32_t win_id, gc_id, wm_proto, wm_del;
    int32_t win_w, win_h, hover_idx, press_idx, focus_idx, drag_slider;
    uint8_t min_kc, max_kc, ksyms_per_kc;
    uint32_t keymap[256 * 2];
} LpCtx;

static uint8_t g_lp_setup[16384];

static size_t lp_align_up(size_t v, size_t a) { return a <= 1u ? v : ((v + a - 1u) & ~(a - 1u)); }
static void lp_copy(char *dst, size_t cap, const char *s, size_t len) {
    if (!dst || cap == 0) return;
    if (!s) { dst[0] = '\0'; return; }
    if (len >= cap) len = cap - 1u;
    if (len > 0) memcpy(dst, s, len);
    dst[len] = '\0';
}
static bool lp_file_exists(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }
static char *lp_read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    char *b = (char *)malloc((size_t)sz + 1u); if (!b) { fclose(f); return NULL; }
    size_t n = sz > 0 ? fread(b, 1, (size_t)sz, f) : 0; fclose(f); b[n] = '\0';
    if (out_len) *out_len = n;
    return b;
}
static void lp_dir_of(const char *path, StrBuf *out) {
    strbuf_clear(out);
    const char *s = strrchr(path, '/');
    if (s) strbuf_push_bytes(out, path, (size_t)(s - path));
    else strbuf_push_char(out, '.');
}
static bool lp_has_file(const LpProg *p, const char *path) {
    for (size_t i = 0; i < p->file_count; i++) if (strcmp(p->files[i].path, path) == 0) return true;
    return false;
}
static void lp_add_file(LpProg *p, const char *path, char *src) {
    if (p->file_count == p->file_cap) {
        size_t nc = p->file_cap ? p->file_cap * 2u : 8u;
        LpFile *g = (LpFile *)realloc(p->files, nc * sizeof(LpFile));
        if (!g) return;
        p->files = g; p->file_cap = nc;
    }
    size_t pl = strlen(path); char *pc = (char *)malloc(pl + 1u);
    if (!pc) return;
    memcpy(pc, path, pl + 1u);
    p->files[p->file_count++] = (LpFile){ pc, src };
}
static bool lp_resolve_mod(const char *importer, StrView mod, StrBuf *out) {
    StrBuf rel, dir, cand; strbuf_init(&rel); strbuf_init(&dir); strbuf_init(&cand);
    for (size_t i = 0; i < mod.len; i++) strbuf_push_char(&rel, mod.data[i] == '.' ? '/' : mod.data[i]);
    strbuf_push_cstr(&rel, ".cz");
    lp_dir_of(importer, &dir);
    strbuf_push_fmt(&cand, "%s/%s", dir.data, rel.data);
    if (lp_file_exists(cand.data)) { strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand)); strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand); return true; }
    if (lp_file_exists(rel.data))  { strbuf_clear(out); strbuf_push_view(out, strbuf_view(&rel));  strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand); return true; }
    char exe[512]; ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1u);
    if (n > 0) {
        exe[n] = '\0'; StrBuf ed; strbuf_init(&ed); lp_dir_of(exe, &ed);
        strbuf_clear(&cand); strbuf_push_fmt(&cand, "%s/%s", ed.data, rel.data);
        if (lp_file_exists(cand.data)) { strbuf_destroy(&ed); strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand)); strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand); return true; }
        strbuf_clear(&cand); strbuf_push_fmt(&cand, "%s/../%s", ed.data, rel.data);
        strbuf_destroy(&ed);
        if (lp_file_exists(cand.data)) { strbuf_clear(out); strbuf_push_view(out, strbuf_view(&cand)); strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand); return true; }
    }
    strbuf_destroy(&rel); strbuf_destroy(&dir); strbuf_destroy(&cand);
    {
        const EmbeddedStdMod *emb = embedded_std_find(mod.data, mod.len);
        if (emb) { strbuf_clear(out); strbuf_push_cstr(out, emb->virt_path); return true; }
    }
    return false;
}
typedef struct LpDeclVec { Decl **items; size_t count, cap; } LpDeclVec;
static void lp_dv_push(LpDeclVec *dv, Decl *d) {
    if (dv->count == dv->cap) {
        size_t nc = dv->cap ? dv->cap * 2u : 32u;
        Decl **g = (Decl **)realloc(dv->items, nc * sizeof(Decl *));
        if (!g) return;
        dv->items = g; dv->cap = nc;
    }
    dv->items[dv->count++] = d;
}
static bool lp_load_rec(const char *path, LpProg *p, DiagList *diags, LpDeclVec *dv, bool is_root) {
    if (lp_has_file(p, path)) return true;
    size_t len = 0;
    char *raw = NULL;
    const EmbeddedStdMod *emb = embedded_std_find(path, strlen(path));
    if (emb) {
        raw = (char *)malloc(emb->len + 1u);
        if (raw) { memcpy(raw, emb->data, emb->len); raw[emb->len] = '\0'; len = emb->len; }
    } else {
        raw = lp_read_file(path, &len);
    }
    if (!raw) {
        SourceSpan sp = { str_from_cstr(path), 1, 1, 0, 1 };
        diag_error(diags, 70, sp, str_view("", 0), "file tidak ditemukan: %s", path);
        return false;
    }
    lp_add_file(p, path, raw);
    StrView fv = str_from_cstr(p->files[p->file_count - 1u].path), sv = str_view(raw, len);
    Lexer lx; TokenVec tks; memset(&tks, 0, sizeof(tks));
    lexer_init(&lx, fv, sv, LEX_MODE_CZ, diags);
    if (!lexer_tokenize_all(&lx, &tks)) { token_vec_destroy(&tks); return false; }
    Program part; memset(&part, 0, sizeof(part));
    TargetInfo tinfo = { "linux", "x86_64" };
    bool ok = parse_program_for_target(&tks, sv, tinfo, &p->arena, diags, &part);
    token_vec_destroy(&tks);
    if (!ok) return false;
    for (size_t i = 0; i < part.decl_count; i++) {
        Decl *d = part.decls[i];
        if (d->kind == DECL_USE && !d->as.use_decl.is_ui) {
            StrBuf mp; strbuf_init(&mp);
            if (!lp_resolve_mod(path, d->as.use_decl.mod_path, &mp)) {
                diag_error(diags, 40, d->span, sv, "modul tidak ditemukan: %.*s",
                           (int)d->as.use_decl.mod_path.len, d->as.use_decl.mod_path.data);
                strbuf_destroy(&mp); return false;
            }
            bool rok = lp_load_rec(mp.data, p, diags, dv, false);
            strbuf_destroy(&mp);
            if (!rok) return false;
        }
    }
    for (size_t i = 0; i < part.decl_count; i++) {
        Decl *d = part.decls[i];
        if (!is_root && d->kind == DECL_USE) continue;
        lp_dv_push(dv, d);
    }
    return true;
}
static void lp_flatten_czi(LpProg *p, const CziNode *n, int32_t parent) {
    if (p->node_count == p->node_cap) {
        int32_t nc = p->node_cap ? p->node_cap * 2 : 16;
        LpNode *g = (LpNode *)realloc(p->nodes, (size_t)nc * sizeof(LpNode));
        if (!g) return;
        p->nodes = g; p->node_cap = nc;
    }
    int32_t idx = p->node_count++;
    LpNode *nd = &p->nodes[idx]; memset(nd, 0, sizeof(*nd));
    if (str_eq_cstr(n->kind, "column"))        nd->kind = LP_COL;
    else if (str_eq_cstr(n->kind, "row"))      nd->kind = LP_ROW;
    else if (str_eq_cstr(n->kind, "button"))   nd->kind = LP_BUTTON;
    else if (str_eq_cstr(n->kind, "input"))    nd->kind = LP_INPUT;
    else if (str_eq_cstr(n->kind, "checkbox")) nd->kind = LP_CHECKBOX;
    else if (str_eq_cstr(n->kind, "progress")) nd->kind = LP_PROGRESS;
    else if (str_eq_cstr(n->kind, "slider"))   nd->kind = LP_SLIDER;
    else if (str_eq_cstr(n->kind, "textarea")) nd->kind = LP_TEXTAREA;
    else if (str_eq_cstr(n->kind, "tab"))      nd->kind = LP_TAB;
    else if (str_eq_cstr(n->kind, "list"))     nd->kind = LP_LIST;
    else                                       nd->kind = LP_LABEL;
    nd->parent_idx = parent; nd->widget_id = n->widget_id; nd->color_rgb = 0xFFFFFFFFu; nd->event_fn_idx = -1;
    if (n->id.len > 0) lp_copy(nd->id_name, sizeof(nd->id_name), n->id.data, n->id.len);
    const CziProp *pr;
    if ((pr = czi_find_prop(n->props, n->prop_count, "padding"))) nd->padding = (int32_t)pr->int_val;
    if ((pr = czi_find_prop(n->props, n->prop_count, "gap"))) nd->gap = (int32_t)pr->int_val;
    if ((pr = czi_find_prop(n->props, n->prop_count, "size"))) nd->font_size = (int32_t)pr->int_val;
    if ((pr = czi_find_prop(n->props, n->prop_count, "value"))) nd->value = (int32_t)pr->int_val;
    if ((pr = czi_find_prop(n->props, n->prop_count, "weight")) && str_eq_cstr(pr->str_val, "bold")) nd->font_bold = 1;
    if ((pr = czi_find_prop(n->props, n->prop_count, "color")) && pr->kind == CZI_VAL_COLOR) nd->color_rgb = pr->color_rgba;
    if ((pr = czi_find_prop(n->props, n->prop_count, "checked")) && pr->kind == CZI_VAL_BOOL && pr->bool_val) nd->checked = 1;
    if ((pr = czi_find_prop(n->props, n->prop_count, "text")) && pr->kind == CZI_VAL_STRING) lp_copy(nd->text, sizeof(nd->text), pr->str_val.data, pr->str_val.len);
    for (size_t i = 0; i < n->child_count; i++) lp_flatten_czi(p, n->children[i], idx);
}
static void lp_prog_destroy(LpProg *p) {
    if (!p) return;
    ir_module_destroy(&p->ir); sema_result_destroy(&p->sema);
    for (size_t i = 0; i < p->file_count; i++) { free(p->files[i].path); free(p->files[i].src); }
    free(p->files); free(p->nodes); free(p->global_mem); free(p->global_offs); free(p->fmt_buf);
    arena_destroy(&p->arena); free(p);
}
static LpProg *lp_load(const char *path, int opt_level, DiagList *diags) {
    LpProg *p = (LpProg *)calloc(1, sizeof(LpProg)); if (!p) return NULL;
    arena_init(&p->arena, 65536u);
    p->width = 400; p->height = 260; p->dark_theme = 1; p->on_load_fn_idx = -1; p->on_timer_fn_idx = -1; p->tick_ms = 250;
    p->fmt_cap = 16384u; p->fmt_buf = (char *)calloc(p->fmt_cap, 1u);
    LpDeclVec dv = {0}; const CziDoc *ui_ptr = NULL; StrView sv = str_view("", 0);
    if (str_ends_with(str_from_cstr(path), str_from_cstr(".czi"))) {
        size_t len = 0; char *raw = lp_read_file(path, &len);
        if (!raw) { SourceSpan sp = { str_from_cstr(path), 1, 1, 0, 1 }; diag_error(diags, 70, sp, sv, "file *.czi tidak ditemukan: %s", path); goto fail; }
        lp_add_file(p, path, raw); sv = str_view(raw, len);
        if (!parse_czi(str_from_cstr(p->files[0].path), sv, &p->arena, diags, &p->ui_doc)) goto fail;
        ui_ptr = &p->ui_doc; p->has_ui = true;
    } else {
        if (!lp_load_rec(path, p, diags, &dv, true)) goto fail;
        sv = str_from_cstr(p->files[0].src);
        for (size_t i = 0; i < dv.count; i++) {
            Decl *d = dv.items[i];
            if (d->kind != DECL_USE || !d->as.use_decl.is_ui) continue;
            StrBuf dir, cp; strbuf_init(&dir); strbuf_init(&cp); lp_dir_of(path, &dir);
            strbuf_push_fmt(&cp, "%s/%.*s", dir.data, (int)d->as.use_decl.ui_path.len, d->as.use_decl.ui_path.data);
            size_t clen = 0; char *craw = lp_read_file(cp.data, &clen);
            if (!craw) { diag_error(diags, 40, d->span, sv, "file *.czi tidak ditemukan: %s", cp.data); strbuf_destroy(&dir); strbuf_destroy(&cp); goto fail; }
            lp_add_file(p, cp.data, craw);
            bool cok = parse_czi(str_from_cstr(p->files[p->file_count - 1u].path), str_view(craw, clen), &p->arena, diags, &p->ui_doc);
            strbuf_destroy(&dir); strbuf_destroy(&cp);
            if (!cok) goto fail;
            ui_ptr = &p->ui_doc; p->has_ui = true; break;
        }
    }
    Program prog = {0}; prog.arena = &p->arena; prog.decl_count = dv.count;
    if (dv.count > 0) { prog.decls = (Decl **)arena_alloc(&p->arena, dv.count * sizeof(Decl *), 8u); memcpy(prog.decls, dv.items, dv.count * sizeof(Decl *)); }
    if (!sema_analyze_with_ui(&prog, ui_ptr, sv, diags, &p->sema)) goto fail;
    if (!ir_generate_with_ui(&prog, &p->sema, ui_ptr, sv, diags, &p->ir)) goto fail;
    if (opt_level > 0) ir_optimize(&p->ir);
    if (!p->has_ui && p->ir.main_func_index < 0) {
        SourceSpan sp = { str_from_cstr(path), 1, 1, 0, 1 };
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
            total = lp_align_up(total, al); p->global_offs[i] = total; total += sz;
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
            const CziDecl *wd = p->ui_doc.decls[i]; if (wd->is_component) continue;
            const CziProp *pr;
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "title"))) lp_copy(p->title, sizeof(p->title), pr->str_val.data, pr->str_val.len);
            else lp_copy(p->title, sizeof(p->title), wd->name.data, wd->name.len);
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "width")) && pr->int_val > 100) p->width = (int32_t)pr->int_val;
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "height")) && pr->int_val > 80) p->height = (int32_t)pr->int_val;
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "tick")) && pr->int_val >= 16) p->tick_ms = (int32_t)pr->int_val;
            if ((pr = czi_find_prop(wd->props, wd->prop_count, "theme")) && str_eq_cstr(pr->str_val, "light")) p->dark_theme = 0;
            for (size_t c = 0; c < wd->child_count; c++) lp_flatten_czi(p, wd->children[c], -1);
            break;
        }
        for (uint32_t f = 0; f < p->ir.func_count; f++) {
            const IrFunc *fn = &p->ir.funcs[f]; if (!fn->is_event) continue;
            if (fn->event_widget_id == -1) p->on_load_fn_idx = (int32_t)f;
            else if (fn->event_widget_id == -2) p->on_timer_fn_idx = (int32_t)f;
            else for (int32_t n = 0; n < p->node_count; n++) {
                if (p->nodes[n].widget_id == fn->event_widget_id) { p->nodes[n].event_fn_idx = (int32_t)f; break; }
            }
        }
    }
    free(dv.items); return p;
fail:
    free(dv.items); lp_prog_destroy(p); return NULL;
}

static uint32_t lvm_sz(const Type *t) { return (t && t->size > 0) ? t->size : 8u; }
static uint64_t lvm_rd(const uint8_t *m, const Type *t) {
    uint32_t sz = lvm_sz(t); bool sg = t && !type_is_float(t) && t->is_signed;
    if (sz == 1u) { uint8_t v = *m; return sg ? (uint64_t)(int64_t)(int8_t)v : (uint64_t)v; }
    if (sz == 2u) { uint16_t v; memcpy(&v, m, 2); return sg ? (uint64_t)(int64_t)(int16_t)v : (uint64_t)v; }
    if (sz == 4u) { uint32_t v; memcpy(&v, m, 4); return sg ? (uint64_t)(int64_t)(int32_t)v : (uint64_t)v; }
    uint64_t v = 0; memcpy(&v, m, 8); return v;
}
static void lvm_wr(uint8_t *m, const Type *t, uint64_t val) {
    uint32_t sz = lvm_sz(t); if (t && t->kind == TY_BOOL) val = val ? 1u : 0u;
    if (sz == 1u) { uint8_t v = (uint8_t)val; memcpy(m, &v, 1); }
    else if (sz == 2u) { uint16_t v = (uint16_t)val; memcpy(m, &v, 2); }
    else if (sz == 4u) { uint32_t v = (uint32_t)val; memcpy(m, &v, 4); }
    else memcpy(m, &val, 8);
}
static double lvm_rdf(const uint8_t *m, const Type *t) {
    if (t && t->kind == TY_F32) { float f; memcpy(&f, m, 4); return (double)f; }
    double d; memcpy(&d, m, 8); return d;
}
static void lvm_wrf(uint8_t *m, const Type *t, double d) {
    if (t && t->kind == TY_F32) { float f = (float)d; memcpy(m, &f, 4); }
    else memcpy(m, &d, 8);
}
static size_t lp_fmt_append(LpProg *p, const char *s, size_t n) {
    size_t av = (p->fmt_pos < p->fmt_cap) ? (p->fmt_cap - p->fmt_pos - 1u) : 0;
    if (n > av) n = av;
    if (n > 0) memcpy(p->fmt_buf + p->fmt_pos, s, n);
    p->fmt_pos += n;
    return n;
}
static void lp_paint(LpCtx *ctx);
static uint64_t lvm_call_extern(LpProg *p, const IrInstr *ins, uint8_t *mem, const size_t *offs) {
    StrView sn = p->ir.externs[ins->sym_index].sym_name;
    uint64_t a[6] = {0};
    for (uint32_t i = 0; i < ins->arg_count && i < 6u; i++) a[i] = lvm_rd(mem + offs[ins->args[i]], NULL);
    if (str_eq_cstr(sn, "cz_linux_write"))  return (uint64_t)write((int)a[0], (const void *)(uintptr_t)a[1], (size_t)a[2]);
    if (str_eq_cstr(sn, "cz_linux_read"))   return (uint64_t)read((int)a[0], (void *)(uintptr_t)a[1], (size_t)a[2]);
    if (str_eq_cstr(sn, "cz_linux_open"))   return (uint64_t)open((const char *)(uintptr_t)a[0], (int)a[1], (mode_t)a[2]);
    if (str_eq_cstr(sn, "cz_linux_close"))  return (uint64_t)close((int)a[0]);
    if (str_eq_cstr(sn, "cz_linux_mmap"))   return (uint64_t)(uintptr_t)mmap((void *)(uintptr_t)a[0], (size_t)a[1], (int)a[2], (int)a[3], (int)a[4], (off_t)a[5]);
    if (str_eq_cstr(sn, "cz_linux_munmap")) return (uint64_t)munmap((void *)(uintptr_t)a[0], (size_t)a[1]);
    if (str_eq_cstr(sn, "cz_linux_socket"))  return (uint64_t)socket((int)a[0], (int)a[1], (int)a[2]);
    if (str_eq_cstr(sn, "cz_linux_connect")) return (uint64_t)connect((int)a[0], (const struct sockaddr *)(uintptr_t)a[1], (socklen_t)a[2]);
    if (str_eq_cstr(sn, "cz_linux_bind"))    return (uint64_t)bind((int)a[0], (const struct sockaddr *)(uintptr_t)a[1], (socklen_t)a[2]);
    if (str_eq_cstr(sn, "cz_linux_listen"))  return (uint64_t)listen((int)a[0], (int)a[1]);
    if (str_eq_cstr(sn, "cz_linux_accept"))  return (uint64_t)accept((int)a[0], (struct sockaddr *)(uintptr_t)a[1], (socklen_t *)(uintptr_t)a[2]);
    if (str_eq_cstr(sn, "cz_linux_setsockopt")) return (uint64_t)setsockopt((int)a[0], (int)a[1], (int)a[2], (const void *)(uintptr_t)a[3], (socklen_t)a[4]);
    if (str_eq_cstr(sn, "cz_linux_sendto"))     return (uint64_t)sendto((int)a[0], (const void *)(uintptr_t)a[1], (size_t)a[2], (int)a[3], (const struct sockaddr *)(uintptr_t)a[4], (socklen_t)a[5]);
    if (str_eq_cstr(sn, "cz_linux_recvfrom"))   return (uint64_t)recvfrom((int)a[0], (void *)(uintptr_t)a[1], (size_t)a[2], (int)a[3], (struct sockaddr *)(uintptr_t)a[4], (socklen_t *)(uintptr_t)a[5]);
    if (str_eq_cstr(sn, "cz_linux_clock_gettime")) return (uint64_t)clock_gettime((clockid_t)a[0], (struct timespec *)(uintptr_t)a[1]);
    if (str_eq_cstr(sn, "cz_linux_nanosleep"))     return (uint64_t)nanosleep((const struct timespec *)(uintptr_t)a[0], (struct timespec *)(uintptr_t)a[1]);
    if (str_eq_cstr(sn, "cz_linux_poll"))          return (uint64_t)poll((struct pollfd *)(uintptr_t)a[0], (nfds_t)a[1], (int)a[2]);
    if (str_eq_cstr(sn, "cz_linux_exit"))   { p->exit_requested = true; p->exit_code = (int)(int32_t)a[0]; return 0; }
    return 0;
}
static uint64_t lvm_exec(LpCtx *ctx, uint32_t fn_idx, const uint8_t **args, uint32_t arg_count, uint8_t *ret_out, int depth) {
    LpProg *p = ctx->prog;
    if (!p || fn_idx >= p->ir.func_count || depth > 256 || p->exit_requested) return 0;
    const IrFunc *fn = &p->ir.funcs[fn_idx];
    size_t *offs = (size_t *)calloc(fn->slot_count ? fn->slot_count : 1u, sizeof(size_t));
    size_t total = 0;
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        uint32_t sz = lvm_sz(fn->slots[s].type);
        uint32_t al = (fn->slots[s].type && fn->slots[s].type->align > 0) ? (fn->slots[s].type->align > 8u ? 8u : fn->slots[s].type->align) : 8u;
        total = lp_align_up(total, al); offs[s] = total; total += sz;
    }
    uint8_t *mem = (uint8_t *)calloc(total ? total : 8u, 1u);
    uint32_t *lbl_pc = (uint32_t *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_LABEL && fn->instrs[i].label_id < fn->label_count) lbl_pc[fn->instrs[i].label_id] = i;
    }
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        if (fn->slots[s].is_param && fn->slots[s].param_index < arg_count && args && args[fn->slots[s].param_index]) {
            memcpy(mem + offs[s], args[fn->slots[s].param_index], lvm_sz(fn->slots[s].type));
        }
    }
    uint64_t rv = 0;
    for (uint32_t pc = 0; pc < fn->instr_count && !p->exit_requested; pc++) {
        const IrInstr *ins = &fn->instrs[pc];
        switch (ins->op) {
            case IR_NOP: case IR_LABEL: case IR_ASM: break;
            case IR_CONST_INT: case IR_CONST_BOOL: case IR_CONST_FLOAT: lvm_wr(mem + offs[ins->dst], ins->type, ins->imm_u64); break;
            case IR_CONST_NULL: lvm_wr(mem + offs[ins->dst], ins->type, 0); break;
            case IR_CONST_STR: {
                const IrString *s = &p->ir.strings[ins->str_id];
                uint64_t sp = (uint64_t)(uintptr_t)(s->data.data ? s->data.data : "");
                uint64_t sl = (uint64_t)s->data.len;
                memcpy(mem + offs[ins->dst], &sp, 8); memcpy(mem + offs[ins->dst] + 8, &sl, 8);
                break;
            }
            case IR_ZERO_MEM: memset(mem + offs[ins->dst], 0, (size_t)ins->imm_u64); break;
            case IR_COPY: memcpy(mem + offs[ins->dst], mem + offs[ins->a], lvm_sz(ins->type)); break;
            case IR_ADDR_OF: { uint64_t a = (uint64_t)(uintptr_t)(mem + offs[ins->a]); memcpy(mem + offs[ins->dst], &a, 8); break; }
            case IR_FIELD_PTR: { uint64_t a = lvm_rd(mem + offs[ins->a], NULL) + ins->imm_u64; memcpy(mem + offs[ins->dst], &a, 8); break; }
            case IR_INDEX_PTR: {
                uint64_t base = lvm_rd(mem + offs[ins->a], NULL);
                int64_t idx = (int64_t)lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type);
                uint64_t a = base + (uint64_t)(idx * (int64_t)ins->imm_u64);
                memcpy(mem + offs[ins->dst], &a, 8); break;
            }
            case IR_LOAD: memcpy(mem + offs[ins->dst], (const void *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL), lvm_sz(ins->type)); break;
            case IR_STORE: memcpy((void *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL), mem + offs[ins->b], lvm_sz(ins->src_type)); break;
            case IR_STR_PTR: memcpy(mem + offs[ins->dst], mem + offs[ins->a], 8); break;
            case IR_STR_LEN: memcpy(mem + offs[ins->dst], mem + offs[ins->a] + 8, 8); break;
            case IR_CAST: lvm_wr(mem + offs[ins->dst], ins->type, lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type)); break;
            case IR_ITOF: lvm_wrf(mem + offs[ins->dst], ins->type, (double)(ins->src_type && ins->src_type->is_signed ? (int64_t)lvm_rd(mem + offs[ins->a], ins->src_type) : (double)lvm_rd(mem + offs[ins->a], ins->src_type))); break;
            case IR_FTOI: lvm_wr(mem + offs[ins->dst], ins->type, (uint64_t)(int64_t)lvm_rdf(mem + offs[ins->a], ins->src_type)); break;
            case IR_FCAST: lvm_wrf(mem + offs[ins->dst], ins->type, lvm_rdf(mem + offs[ins->a], ins->src_type)); break;
            case IR_FNEG: lvm_wrf(mem + offs[ins->dst], ins->type, -lvm_rdf(mem + offs[ins->a], ins->type)); break;
            case IR_NEG: lvm_wr(mem + offs[ins->dst], ins->type, (uint64_t)(-(int64_t)lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type))); break;
            case IR_NOT: { uint64_t v = lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type); lvm_wr(mem + offs[ins->dst], ins->type, (ins->type && ins->type->kind == TY_BOOL) ? !v : ~v); break; }
            case IR_ADD: lvm_wr(mem + offs[ins->dst], ins->type, lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) + lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type)); break;
            case IR_SUB: lvm_wr(mem + offs[ins->dst], ins->type, lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) - lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type)); break;
            case IR_MUL: lvm_wr(mem + offs[ins->dst], ins->type, lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) * lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type)); break;
            case IR_DIV: {
                uint64_t a = lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type), b = lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type);
                lvm_wr(mem + offs[ins->dst], ins->type, b == 0 ? 0 : (ins->type && ins->type->is_signed ? (uint64_t)((int64_t)a / (int64_t)b) : a / b)); break;
            }
            case IR_MOD: {
                uint64_t a = lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type), b = lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type);
                lvm_wr(mem + offs[ins->dst], ins->type, b == 0 ? 0 : (ins->type && ins->type->is_signed ? (uint64_t)((int64_t)a % (int64_t)b) : a % b)); break;
            }
            case IR_AND: lvm_wr(mem + offs[ins->dst], ins->type, lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) & lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type)); break;
            case IR_OR:  lvm_wr(mem + offs[ins->dst], ins->type, lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) | lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type)); break;
            case IR_XOR: lvm_wr(mem + offs[ins->dst], ins->type, lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) ^ lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type)); break;
            case IR_SHL: lvm_wr(mem + offs[ins->dst], ins->type, lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) << (lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type) & 63u)); break;
            case IR_SHR: {
                uint64_t a = lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type), sh = lvm_rd(mem + offs[ins->b], fn->slots[ins->b].type) & 63u;
                lvm_wr(mem + offs[ins->dst], ins->type, (ins->type && ins->type->is_signed) ? (uint64_t)((int64_t)a >> sh) : (a >> sh)); break;
            }
            case IR_FADD: lvm_wrf(mem + offs[ins->dst], ins->type, lvm_rdf(mem + offs[ins->a], ins->type) + lvm_rdf(mem + offs[ins->b], ins->type)); break;
            case IR_FSUB: lvm_wrf(mem + offs[ins->dst], ins->type, lvm_rdf(mem + offs[ins->a], ins->type) - lvm_rdf(mem + offs[ins->b], ins->type)); break;
            case IR_FMUL: lvm_wrf(mem + offs[ins->dst], ins->type, lvm_rdf(mem + offs[ins->a], ins->type) * lvm_rdf(mem + offs[ins->b], ins->type)); break;
            case IR_FDIV: lvm_wrf(mem + offs[ins->dst], ins->type, lvm_rdf(mem + offs[ins->a], ins->type) / lvm_rdf(mem + offs[ins->b], ins->type)); break;
            case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT: case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                uint64_t a = lvm_rd(mem + offs[ins->a], ins->src_type), b = lvm_rd(mem + offs[ins->b], ins->src_type);
                bool sg = ins->src_type && ins->src_type->is_signed, r = false;
                if (ins->op == IR_CMP_EQ) r = (a == b);
                else if (ins->op == IR_CMP_NE) r = (a != b);
                else if (ins->op == IR_CMP_LT) r = sg ? ((int64_t)a < (int64_t)b) : (a < b);
                else if (ins->op == IR_CMP_LE) r = sg ? ((int64_t)a <= (int64_t)b) : (a <= b);
                else if (ins->op == IR_CMP_GT) r = sg ? ((int64_t)a > (int64_t)b) : (a > b);
                else r = sg ? ((int64_t)a >= (int64_t)b) : (a >= b);
                lvm_wr(mem + offs[ins->dst], ins->type, r ? 1u : 0u); break;
            }
            case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT: case IR_FCMP_LE: case IR_FCMP_GT: case IR_FCMP_GE: {
                double a = lvm_rdf(mem + offs[ins->a], ins->src_type), b = lvm_rdf(mem + offs[ins->b], ins->src_type);
                bool r = (ins->op == IR_FCMP_EQ) ? (a == b) : (ins->op == IR_FCMP_NE) ? (a != b) :
                         (ins->op == IR_FCMP_LT) ? (a < b) : (ins->op == IR_FCMP_LE) ? (a <= b) :
                         (ins->op == IR_FCMP_GT) ? (a > b) : (a >= b);
                lvm_wr(mem + offs[ins->dst], ins->type, r ? 1u : 0u); break;
            }
            case IR_JMP: pc = lbl_pc[ins->label_id]; break;
            case IR_JMP_IF: if (lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) != 0) pc = lbl_pc[ins->label_id]; break;
            case IR_JMP_UNLESS: if (lvm_rd(mem + offs[ins->a], fn->slots[ins->a].type) == 0) pc = lbl_pc[ins->label_id]; break;
            case IR_LOAD_GLOBAL: if (p->global_mem && ins->sym_index < p->ir.global_count) memcpy(mem + offs[ins->dst], p->global_mem + p->global_offs[ins->sym_index], lvm_sz(ins->type)); break;
            case IR_STORE_GLOBAL: if (p->global_mem && ins->sym_index < p->ir.global_count) memcpy(p->global_mem + p->global_offs[ins->sym_index], mem + offs[ins->a], lvm_sz(ins->src_type)); break;
            case IR_ADDR_GLOBAL: if (p->global_mem && ins->sym_index < p->ir.global_count) { uint64_t a = (uint64_t)(uintptr_t)(p->global_mem + p->global_offs[ins->sym_index]); memcpy(mem + offs[ins->dst], &a, 8); } break;
            case IR_FMT_BEGIN: {
                if (p->fmt_pos > p->fmt_cap / 2u) p->fmt_pos = 0;
                uint64_t base = (uint64_t)(uintptr_t)(p->fmt_buf + p->fmt_pos), z = 0;
                memcpy(mem + offs[ins->dst], &base, 8); memcpy(mem + offs[ins->dst] + 8, &z, 8); break;
            }
            case IR_FMT_APPEND_STR: {
                const char *sp = (const char *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL);
                uint64_t sl = 0, cur = 0; memcpy(&sl, mem + offs[ins->a] + 8, 8);
                size_t cp = sp ? lp_fmt_append(p, sp, (size_t)sl) : 0;
                memcpy(&cur, mem + offs[ins->dst] + 8, 8); cur += (uint64_t)cp; memcpy(mem + offs[ins->dst] + 8, &cur, 8); break;
            }
            case IR_FMT_APPEND_INT: {
                char num[64]; size_t nl = 0;
                if (ins->src_type && ins->src_type->kind == TY_BOOL) {
                    const char *bs = lvm_rd(mem + offs[ins->a], ins->src_type) ? "true" : "false";
                    nl = strlen(bs); memcpy(num, bs, nl);
                } else if (ins->src_type && ins->src_type->is_signed) {
                    int r = snprintf(num, sizeof(num), "%lld", (long long)(int64_t)lvm_rd(mem + offs[ins->a], ins->src_type));
                    nl = r > 0 ? (size_t)r : 0;
                } else {
                    int r = snprintf(num, sizeof(num), "%llu", (unsigned long long)lvm_rd(mem + offs[ins->a], ins->src_type));
                    nl = r > 0 ? (size_t)r : 0;
                }
                size_t cp = lp_fmt_append(p, num, nl); uint64_t cur = 0;
                memcpy(&cur, mem + offs[ins->dst] + 8, 8); cur += (uint64_t)cp; memcpy(mem + offs[ins->dst] + 8, &cur, 8); break;
            }
            case IR_FMT_FINISH: (void)lp_fmt_append(p, "", 1u); break;
            case IR_UI_SET_TEXT: {
                int32_t wid = (int32_t)ins->imm_u64;
                const char *sp = (const char *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL);
                uint64_t sl = 0; memcpy(&sl, mem + offs[ins->a] + 8, 8);
                for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].widget_id == wid) { lp_copy(p->nodes[i].text, LP_TEXT_CAP, sp, (size_t)sl); break; }
                break;
            }
            case IR_UI_GET_TEXT: {
                int32_t wid = (int32_t)ins->imm_u64;
                const char *sp = "";
                for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].widget_id == wid) { sp = p->nodes[i].text; break; }
                uint64_t sp_u = (uint64_t)(uintptr_t)sp, sl = (uint64_t)strlen(sp);
                memcpy(mem + offs[ins->dst], &sp_u, 8);
                memcpy(mem + offs[ins->dst] + 8, &sl, 8);
                break;
            }
            case IR_UI_SET_VALUE: {
                int32_t wid = (int32_t)ins->imm_u64;
                int64_t v = (int64_t)lvm_rd(mem + offs[ins->a], ins->src_type);
                for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].widget_id == wid) {
                    p->nodes[i].value = (int32_t)v;
                    if (p->nodes[i].kind == LP_CHECKBOX) p->nodes[i].checked = v ? 1 : 0;
                    break;
                }
                break;
            }
            case IR_UI_GET_VALUE: {
                int32_t wid = (int32_t)ins->imm_u64; int64_t v = 0;
                for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].widget_id == wid) {
                    v = (p->nodes[i].kind == LP_CHECKBOX) ? (p->nodes[i].checked ? 1 : 0) : (int64_t)p->nodes[i].value;
                    break;
                }
                lvm_wr(mem + offs[ins->dst], ins->type, (uint64_t)v);
                break;
            }
            case IR_UI_MARK_DIRTY: if (ctx->fd >= 0) lp_paint(ctx); break;
            case IR_CALL: {
                const uint8_t **ca = ins->arg_count ? (const uint8_t **)malloc(ins->arg_count * sizeof(const uint8_t *)) : NULL;
                for (uint32_t a = 0; a < ins->arg_count; a++) ca[a] = mem + offs[ins->args[a]];
                lvm_exec(ctx, ins->sym_index, ca, ins->arg_count, ins->dst >= 0 ? (mem + offs[ins->dst]) : NULL, depth + 1);
                free(ca); break;
            }
            case IR_EXTERN_CALL: {
                uint64_t er = lvm_call_extern(p, ins, mem, offs);
                if (ins->dst >= 0 && !p->exit_requested) lvm_wr(mem + offs[ins->dst], ins->type, er);
                break;
            }
            case IR_RET:
                if (ins->a >= 0) {
                    if (ret_out) memcpy(ret_out, mem + offs[ins->a], lvm_sz(fn->ret_type));
                    if (!fn->ret_type || !type_is_aggregate(fn->ret_type)) rv = lvm_rd(mem + offs[ins->a], fn->ret_type);
                }
                goto done;
        }
    }
done:
    free(mem); free(offs); free(lbl_pc);
    return rv;
}

/* Zero-libX11 X11 core protocol renderer for Linux cz preview */
static void lpx_u16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void lpx_i16(uint8_t *b, int32_t v)  { lpx_u16(b, (uint16_t)(int16_t)v); }
static void lpx_u32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static uint16_t lpx_g16(const uint8_t *b) { return (uint16_t)b[0] | ((uint16_t)b[1] << 8); }
static uint32_t lpx_g32(const uint8_t *b) { return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }
static int lpx_wr(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf; size_t off = 0;
    while (off < len) { ssize_t w = write(fd, p + off, len - off); if (w <= 0) return 0; off += (size_t)w; }
    return 1;
}
static int lpx_rd(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf; size_t off = 0;
    while (off < len) { ssize_t r = read(fd, p + off, len - off); if (r <= 0) return 0; off += (size_t)r; }
    return 1;
}
static void lpx_fill(const LpCtx *c, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb) {
    if (w <= 0 || h <= 0) return;
    uint8_t g[16] = { 56, 0 }; lpx_u16(g + 2, 4); lpx_u32(g + 4, c->gc_id); lpx_u32(g + 8, 4u); lpx_u32(g + 12, rgb & 0xFFFFFFu);
    (void)lpx_wr(c->fd, g, sizeof(g));
    uint8_t r[20] = { 70, 0 }; lpx_u16(r + 2, 5); lpx_u32(r + 4, c->win_id); lpx_u32(r + 8, c->gc_id);
    lpx_i16(r + 12, x); lpx_i16(r + 14, y); lpx_u16(r + 16, (uint16_t)w); lpx_u16(r + 18, (uint16_t)h);
    (void)lpx_wr(c->fd, r, sizeof(r));
}
static void lpx_rect(const LpCtx *c, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb) {
    if (w <= 1 || h <= 1) return;
    uint8_t g[16] = { 56, 0 }; lpx_u16(g + 2, 4); lpx_u32(g + 4, c->gc_id); lpx_u32(g + 8, 4u); lpx_u32(g + 12, rgb & 0xFFFFFFu);
    (void)lpx_wr(c->fd, g, sizeof(g));
    uint8_t r[20] = { 67, 0 }; lpx_u16(r + 2, 5); lpx_u32(r + 4, c->win_id); lpx_u32(r + 8, c->gc_id);
    lpx_i16(r + 12, x); lpx_i16(r + 14, y); lpx_u16(r + 16, (uint16_t)(w - 1)); lpx_u16(r + 18, (uint16_t)(h - 1));
    (void)lpx_wr(c->fd, r, sizeof(r));
}
static void lpx_text(const LpCtx *c, int32_t x, int32_t y, const char *s, uint32_t fg, uint32_t bg) {
    size_t len = s ? strlen(s) : 0; if (len == 0) return; if (len > 255u) len = 255u;
    uint8_t gc[20] = { 56, 0 }; lpx_u16(gc + 2, 5); lpx_u32(gc + 4, c->gc_id); lpx_u32(gc + 8, 12u);
    lpx_u32(gc + 12, fg & 0xFFFFFFu); lpx_u32(gc + 16, bg & 0xFFFFFFu);
    (void)lpx_wr(c->fd, gc, sizeof(gc));
    size_t pad = (4u - (len & 3u)) & 3u, total = 16u + len + pad;
    uint8_t req[276]; memset(req, 0, total);
    req[0] = 76; req[1] = (uint8_t)len; lpx_u16(req + 2, (uint16_t)(total / 4u));
    lpx_u32(req + 4, c->win_id); lpx_u32(req + 8, c->gc_id); lpx_i16(req + 12, x); lpx_i16(req + 14, y);
    memcpy(req + 16, s, len); (void)lpx_wr(c->fd, req, total);
}
static int32_t lp_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int32_t lp_split_cnt(const char *s) {
    if (!s || !s[0]) return 1;
    int32_t cnt = 1;
    for (size_t i = 0; s[i]; i++) if (s[i] == '|' || s[i] == '\n') cnt++;
    return cnt;
}
static int32_t lp_split_get(const char *s, int32_t idx, const char **out_p) {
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
static int32_t lp_measure_h(const LpProg *p, int32_t idx) {
    const LpNode *n = &p->nodes[idx];
    if (n->kind == LP_LABEL) return (n->font_size > 0 ? n->font_size : 14) + 12;
    if (n->kind == LP_BUTTON || n->kind == LP_INPUT) return 38;
    if (n->kind == LP_CHECKBOX) return 30;
    if (n->kind == LP_PROGRESS) return 22;
    if (n->kind == LP_SLIDER)   return 28;
    if (n->kind == LP_TEXTAREA) return 68;
    if (n->kind == LP_TAB)      return 28;
    if (n->kind == LP_LIST)     return 64;
    if (n->kind == LP_ROW) {
        int32_t mh = 0; for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].parent_idx == idx) { int32_t h = lp_measure_h(p, i); if (h > mh) mh = h; }
        return mh + n->padding * 2;
    }
    int32_t total = n->padding * 2, ch = 0;
    for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].parent_idx == idx) { if (ch > 0) total += n->gap; total += lp_measure_h(p, i); ch++; }
    return total;
}
static void lp_layout_sub(LpProg *p, int32_t idx, LpRect box) {
    LpNode *n = &p->nodes[idx]; n->rect = box;
    if (n->kind != LP_COL && n->kind != LP_ROW) return;
    int32_t ix = box.left + n->padding, iy = box.top + n->padding, iw = (box.right - box.left) - n->padding * 2;
    if (iw < 0) iw = 0;
    int32_t cc = 0; for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].parent_idx == idx) cc++;
    if (cc == 0) return;
    if (n->kind == LP_COL) {
        int32_t y = iy; for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].parent_idx == idx) {
            int32_t h = lp_measure_h(p, i); lp_layout_sub(p, i, (LpRect){ ix, y, ix + iw, y + h }); y += h + n->gap;
        }
    } else {
        int32_t cw = (iw - n->gap * (cc - 1)) / cc; if (cw < 20) cw = 20;
        int32_t x = ix; for (int32_t i = 0; i < p->node_count; i++) if (p->nodes[i].parent_idx == idx) {
            int32_t h = lp_measure_h(p, i); lp_layout_sub(p, i, (LpRect){ x, iy, x + cw, iy + h }); x += cw + n->gap;
        }
    }
}
static void lp_relayout(LpCtx *c) {
    LpRect r = { 0, 0, c->win_w, c->win_h };
    for (int32_t i = 0; i < c->prog->node_count; i++) if (c->prog->nodes[i].parent_idx < 0) lp_layout_sub(c->prog, i, r);
}
static void lp_paint(LpCtx *c) {
    if (c->fd < 0 || !c->prog) return;
    int dark = c->prog->dark_theme;
    uint32_t bg = dark ? 0x0F172Au : 0xF8FAFCu, fg = dark ? 0xF8FAFCu : 0x0F172Au;
    uint32_t bbg = dark ? 0x1E293Bu : 0xE2E8F0u, acc = 0x2563EBu, brd = dark ? 0x475569u : 0x94A3B8u;
    lpx_fill(c, 0, 0, c->win_w, c->win_h, bg);
    for (int32_t i = 0; i < c->prog->node_count; i++) {
        const LpNode *n = &c->prog->nodes[i]; LpRect r = n->rect;
        int32_t w = r.right - r.left, h = r.bottom - r.top;
        if (n->kind == LP_LABEL) {
            uint32_t tc = (n->color_rgb != 0xFFFFFFFFu) ? (n->color_rgb & 0xFFFFFFu) : fg;
            lpx_text(c, r.left, r.top + h / 2 + 4, n->text, tc, bg);
        } else if (n->kind == LP_BUTTON) {
            uint32_t f = (i == c->press_idx) ? acc : bbg;
            lpx_fill(c, r.left, r.top, w, h, f); lpx_rect(c, r.left, r.top, w, h, brd);
            lpx_text(c, r.left + 10, r.top + h / 2 + 4, n->text, (i == c->press_idx) ? 0xFFFFFFu : fg, f);
        } else if (n->kind == LP_INPUT) {
            uint32_t f = dark ? 0x0F172Au : 0xFFFFFFu;
            lpx_fill(c, r.left, r.top, w, h, f); lpx_rect(c, r.left, r.top, w, h, (i == c->focus_idx) ? acc : brd);
            lpx_text(c, r.left + 8, r.top + h / 2 + 4, n->text, fg, f);
        } else if (n->kind == LP_CHECKBOX) {
            int32_t cy = r.top + h / 2;
            lpx_fill(c, r.left + 2, cy - 8, 16, 16, n->checked ? acc : bbg);
            lpx_rect(c, r.left + 2, cy - 8, 16, 16, n->checked ? acc : brd);
            if (n->checked) lpx_fill(c, r.left + 6, cy - 4, 8, 8, 0xFFFFFFu);
            lpx_text(c, r.left + 26, cy + 4, n->text, fg, bg);
        } else if (n->kind == LP_PROGRESS) {
            int32_t pct = lp_clamp(n->value, 0, 100);
            lpx_fill(c, r.left, r.top + 3, w, h - 6, bbg);
            lpx_rect(c, r.left, r.top + 3, w, h - 6, brd);
            int32_t fw = ((w - 4) * pct) / 100;
            if (fw > 0) lpx_fill(c, r.left + 2, r.top + 5, fw, h - 10, acc);
        } else if (n->kind == LP_SLIDER) {
            int32_t pct = lp_clamp(n->value, 0, 100);
            int32_t cy = r.top + h / 2, tw = w > 12 ? (w - 12) : w;
            int32_t kx = r.left + 6 + (tw * pct) / 100;
            lpx_fill(c, r.left + 6, cy - 3, tw, 6, brd);
            lpx_fill(c, r.left + 6, cy - 3, kx - (r.left + 6), 6, acc);
            lpx_fill(c, kx - 5, cy - 6, 10, 12, acc);
        } else if (n->kind == LP_TEXTAREA || n->kind == LP_LIST) {
            uint32_t f = dark ? 0x0F172Au : 0xFFFFFFu;
            lpx_fill(c, r.left, r.top, w, h, f); lpx_rect(c, r.left, r.top, w, h, (i == c->focus_idx) ? acc : brd);
            int32_t cnt = lp_split_cnt(n->text), sel = lp_clamp(n->value, 0, cnt > 0 ? cnt - 1 : 0);
            for (int32_t li = 0; li < cnt && r.top + 3 + li * 20 < r.bottom - 4; li++) {
                const char *sp = NULL; int32_t sl = lp_split_get(n->text, li, &sp);
                char tmp[LP_TEXT_CAP]; lp_copy(tmp, sizeof(tmp), sp, (size_t)sl);
                uint32_t rbg = f, rfg = fg;
                if (n->kind == LP_LIST && li == sel) {
                    lpx_fill(c, r.left + 2, r.top + 2 + li * 20, w - 4, 19, acc);
                    rbg = acc; rfg = 0xFFFFFFu;
                }
                lpx_text(c, r.left + 8, r.top + 16 + li * 20, tmp, rfg, rbg);
            }
        } else if (n->kind == LP_TAB) {
            int32_t cnt = lp_split_cnt(n->text), sel = lp_clamp(n->value, 0, cnt > 0 ? cnt - 1 : 0);
            int32_t tw = w / (cnt > 0 ? cnt : 1);
            for (int32_t ti = 0; ti < cnt; ti++) {
                uint32_t tf = (ti == sel) ? (dark ? 0x1E3A8Au : 0xDBEAFEu) : bbg;
                lpx_fill(c, r.left + ti * tw, r.top, tw, h, tf);
                if (ti == sel) lpx_fill(c, r.left + ti * tw, r.bottom - 2, tw, 2, acc);
                const char *sp = NULL; int32_t sl = lp_split_get(n->text, ti, &sp);
                char tmp[LP_TEXT_CAP]; lp_copy(tmp, sizeof(tmp), sp, (size_t)sl);
                lpx_text(c, r.left + ti * tw + 8, r.top + h / 2 + 4, tmp, fg, tf);
            }
        }
    }
}
static int lpx_load_cookie(uint8_t out_c[16]) {
    const char *cands[4] = { getenv("XAUTHORITY"), "/tmp/.Xauthority", "/root/.Xauthority", ".Xauthority" };
    for (int ci = 0; ci < 4; ci++) {
        if (!cands[ci] || !cands[ci][0]) continue;
        int fd = open(cands[ci], O_RDONLY); if (fd < 0) continue;
        uint8_t buf[512]; ssize_t n = read(fd, buf, sizeof(buf)); close(fd);
        size_t pos = 0;
        while (n > 12 && pos + 4u <= (size_t)n) {
            pos += 2u;
            uint16_t al = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]); pos += 2u; if (pos + al + 2u > (size_t)n) break; pos += al;
            uint16_t nl = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]); pos += 2u; if (pos + nl + 2u > (size_t)n) break; pos += nl;
            uint16_t pl = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]); pos += 2u; if (pos + pl + 2u > (size_t)n) break;
            const uint8_t *pr = buf + pos; pos += pl;
            uint16_t dl = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]); pos += 2u; if (pos + dl > (size_t)n) break;
            const uint8_t *dd = buf + pos; pos += dl;
            if (pl == 18 && dl == 16 && memcmp(pr, "MIT-MAGIC-COOKIE-1", 18) == 0) { memcpy(out_c, dd, 16); return 1; }
        }
    }
    return 0;
}
static uint32_t lpx_atom(const LpCtx *c, const char *name) {
    size_t len = strlen(name), pad = (4u - (len & 3u)) & 3u, total = 8u + len + pad;
    uint8_t req[64]; if (total > sizeof(req)) return 0;
    memset(req, 0, total); req[0] = 16; lpx_u16(req + 2, (uint16_t)(total / 4u)); lpx_u16(req + 4, (uint16_t)len);
    memcpy(req + 8, name, len);
    if (!lpx_wr(c->fd, req, total)) return 0;
    uint8_t rep[32]; if (!lpx_rd(c->fd, rep, sizeof(rep)) || rep[0] != 1) return 0;
    return lpx_g32(rep + 8);
}

int driver_preview(const BuildOptions *opts, const char *input_path) {
    DiagList diags; diag_init(&diags);
    LpProg *prog = lp_load(input_path, opts ? opts->opt_level : 1, &diags);
    if (!prog) {
        StrBuf sb; strbuf_init(&sb); diag_format_all(&diags, &sb);
        if (sb.data) fputs(sb.data, stderr);
        strbuf_destroy(&sb); diag_destroy(&diags); return 1;
    }
    diag_destroy(&diags);

    LpCtx ctx; memset(&ctx, 0, sizeof(ctx));
    ctx.prog = prog; ctx.fd = -1; ctx.hover_idx = -1; ctx.press_idx = -1; ctx.focus_idx = -1; ctx.drag_slider = -1;

    if (!prog->has_ui) {
        uint64_t rv = lvm_exec(&ctx, (uint32_t)prog->ir.main_func_index, NULL, 0, NULL, 0);
        int rc = prog->exit_requested ? prog->exit_code : (int)(int32_t)rv;
        lp_prog_destroy(prog); return rc;
    }
    if (opts && opts->headless_test) {
        if (prog->on_load_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->on_load_fn_idx, NULL, 0, NULL, 0);
        if (prog->on_timer_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->on_timer_fn_idx, NULL, 0, NULL, 0);
        int32_t fired = 0;
        for (int32_t i = 0; i < prog->node_count; i++) {
            int32_t k = prog->nodes[i].kind;
            if ((k == LP_BUTTON || k == LP_CHECKBOX) && prog->nodes[i].event_fn_idx >= 0) {
                if (k == LP_CHECKBOX) prog->nodes[i].checked = !prog->nodes[i].checked;
                lvm_exec(&ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                fired++;
            }
        }
        for (int32_t i = 0; i < prog->node_count; i++) {
            if (prog->nodes[i].id_name[0]) {
                printf("PREVIEW_WIDGET:%s=%s\n", prog->nodes[i].id_name, prog->nodes[i].text);
                int32_t k = prog->nodes[i].kind;
                if (k == LP_PROGRESS || k == LP_SLIDER || k == LP_TAB || k == LP_LIST)
                    printf("PREVIEW_VAL:%s=%d\n", prog->nodes[i].id_name, prog->nodes[i].value);
            }
        }
        printf("PREVIEW_OK:platform=linux,nodes=%d,handlers=%d\n", prog->node_count, fired);
        int rc = prog->exit_requested ? prog->exit_code : 0;
        lp_prog_destroy(prog); return rc;
    }

    ctx.fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (ctx.fd < 0) { lp_prog_destroy(prog); return 2; }
    struct sockaddr_un addr; memset(&addr, 0, sizeof(addr)); addr.sun_family = AF_UNIX;
    const char *sp = "/tmp/.X11-unix/X0"; memcpy(addr.sun_path, sp, strlen(sp));
    if (connect(ctx.fd, (struct sockaddr *)&addr, (socklen_t)(sizeof(addr.sun_family) + strlen(sp) + 1u)) != 0) {
        close(ctx.fd); lp_prog_destroy(prog); return 3;
    }
    uint8_t cookie[16];
    if (lpx_load_cookie(cookie)) {
        uint8_t req[48]; memset(req, 0, sizeof(req));
        req[0] = 'l'; lpx_u16(req + 2, 11); lpx_u16(req + 6, 18); lpx_u16(req + 8, 16);
        memcpy(req + 12, "MIT-MAGIC-COOKIE-1", 18); memcpy(req + 32, cookie, 16);
        if (!lpx_wr(ctx.fd, req, sizeof(req))) { close(ctx.fd); lp_prog_destroy(prog); return 4; }
    } else {
        uint8_t req[12] = { 'l', 0, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        if (!lpx_wr(ctx.fd, req, sizeof(req))) { close(ctx.fd); lp_prog_destroy(prog); return 4; }
    }
    uint8_t shdr[8]; if (!lpx_rd(ctx.fd, shdr, sizeof(shdr)) || shdr[0] != 1) { close(ctx.fd); lp_prog_destroy(prog); return 5; }
    uint32_t slen = (uint32_t)lpx_g16(shdr + 6) * 4u, keep = slen < sizeof(g_lp_setup) ? slen : (uint32_t)sizeof(g_lp_setup);
    if (!lpx_rd(ctx.fd, g_lp_setup, keep)) { close(ctx.fd); lp_prog_destroy(prog); return 6; }
    uint32_t rem = slen - keep; uint8_t sink[256];
    while (rem > 0) { uint32_t ch = rem < sizeof(sink) ? rem : (uint32_t)sizeof(sink); if (!lpx_rd(ctx.fd, sink, ch)) { close(ctx.fd); lp_prog_destroy(prog); return 6; } rem -= ch; }
    uint32_t rid = lpx_g32(g_lp_setup + 4); ctx.min_kc = g_lp_setup[26]; ctx.max_kc = g_lp_setup[27];
    uint16_t vlen = lpx_g16(g_lp_setup + 16); uint8_t nfmt = g_lp_setup[21];
    size_t soff = 32u + ((vlen + 3u) & ~3u) + (size_t)nfmt * 8u;
    if (soff + 40u > keep) { close(ctx.fd); lp_prog_destroy(prog); return 7; }
    const uint8_t *scr = g_lp_setup + soff;
    ctx.win_id = rid | 1u; ctx.gc_id = rid | 2u; ctx.win_w = prog->width; ctx.win_h = prog->height;
    uint8_t cw[40]; memset(cw, 0, sizeof(cw));
    cw[0] = 1; cw[1] = scr[38]; lpx_u16(cw + 2, 10);
    lpx_u32(cw + 4, ctx.win_id); lpx_u32(cw + 8, lpx_g32(scr));
    lpx_u16(cw + 16, (uint16_t)ctx.win_w); lpx_u16(cw + 18, (uint16_t)ctx.win_h);
    lpx_u16(cw + 22, 1); lpx_u32(cw + 24, lpx_g32(scr + 32));
    lpx_u32(cw + 28, 0x00000002u | 0x00000800u); lpx_u32(cw + 32, prog->dark_theme ? 0x0F172Au : 0xF8FAFCu);
    lpx_u32(cw + 36, 0x00000001u | 0x00000004u | 0x00000008u | 0x00008000u | 0x00020000u);
    (void)lpx_wr(ctx.fd, cw, sizeof(cw));
    uint8_t gc[16] = { 55, 0 }; lpx_u16(gc + 2, 4); lpx_u32(gc + 4, ctx.gc_id); lpx_u32(gc + 8, ctx.win_id);
    (void)lpx_wr(ctx.fd, gc, sizeof(gc));
    ctx.wm_proto = lpx_atom(&ctx, "WM_PROTOCOLS"); ctx.wm_del = lpx_atom(&ctx, "WM_DELETE_WINDOW");
    if (ctx.wm_proto && ctx.wm_del) {
        uint8_t cp[28]; memset(cp, 0, sizeof(cp)); cp[0] = 18; lpx_u16(cp + 2, 7);
        lpx_u32(cp + 4, ctx.win_id); lpx_u32(cp + 8, ctx.wm_proto); lpx_u32(cp + 12, 4u);
        cp[16] = 32; lpx_u32(cp + 20, 1u); lpx_u32(cp + 24, ctx.wm_del);
        (void)lpx_wr(ctx.fd, cp, sizeof(cp));
    }
    if (prog->title[0]) {
        size_t tl = strlen(prog->title); if (tl > 200u) tl = 200u;
        size_t pad = (4u - (tl & 3u)) & 3u, tot = 24u + tl + pad;
        uint8_t tr[232]; memset(tr, 0, tot); tr[0] = 18; lpx_u16(tr + 2, (uint16_t)(tot / 4u));
        lpx_u32(tr + 4, ctx.win_id); lpx_u32(tr + 8, 39u); lpx_u32(tr + 12, 31u);
        tr[16] = 8; lpx_u32(tr + 20, (uint32_t)tl); memcpy(tr + 24, prog->title, tl);
        (void)lpx_wr(ctx.fd, tr, tot);
    }
    if (ctx.max_kc > ctx.min_kc) {
        uint8_t km[8] = { 101, 0, 2, 0, ctx.min_kc, (uint8_t)(ctx.max_kc - ctx.min_kc + 1u), 0, 0 };
        if (lpx_wr(ctx.fd, km, sizeof(km))) {
            uint8_t kh[32]; if (lpx_rd(ctx.fd, kh, sizeof(kh)) && kh[0] == 1) {
                ctx.ksyms_per_kc = kh[1]; uint32_t ex = lpx_g32(kh + 4) * 4u; size_t k = 0;
                while (ex >= 4u) {
                    uint8_t kb[4]; if (!lpx_rd(ctx.fd, kb, 4u)) break; ex -= 4u;
                    if (ctx.ksyms_per_kc > 0) {
                        size_t ki = k / ctx.ksyms_per_kc, col = k % ctx.ksyms_per_kc;
                        if (ki < 256u && col < 2u) ctx.keymap[ki * 2u + col] = lpx_g32(kb);
                    }
                    k++;
                }
            }
        }
    }
    lp_relayout(&ctx);
    if (prog->on_load_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->on_load_fn_idx, NULL, 0, NULL, 0);
    uint8_t mw[8] = { 8, 0, 2, 0 }; lpx_u32(mw + 4, ctx.win_id); (void)lpx_wr(ctx.fd, mw, sizeof(mw));

    uint8_t ev[32];
    while (!prog->exit_requested) {
        if (prog->on_timer_fn_idx >= 0) {
            struct pollfd pfd = { ctx.fd, POLLIN, 0 };
            int prc = poll(&pfd, 1, prog->tick_ms >= 16 ? prog->tick_ms : 250);
            if (prc == 0) { lvm_exec(&ctx, (uint32_t)prog->on_timer_fn_idx, NULL, 0, NULL, 0); continue; }
            if (prc < 0) break;
        }
        if (!lpx_rd(ctx.fd, ev, sizeof(ev))) break;
        uint8_t ty = ev[0] & 0x7Fu;
        if (ty == 12) lp_paint(&ctx);
        else if (ty == 22) { ctx.win_w = (int32_t)lpx_g16(ev + 20); ctx.win_h = (int32_t)lpx_g16(ev + 22); lp_relayout(&ctx); lp_paint(&ctx); }
        else if (ty == 33 && lpx_g32(ev + 12) == ctx.wm_del) break;
        else if (ty == 6 && ctx.drag_slider >= 0) {
            int32_t mx = (int16_t)lpx_g16(ev + 24); LpRect r = prog->nodes[ctx.drag_slider].rect;
            int32_t tw = (r.right - r.left) - 12;
            prog->nodes[ctx.drag_slider].value = tw > 0 ? lp_clamp(((mx - (r.left + 6)) * 100) / tw, 0, 100) : 0;
            lp_paint(&ctx);
        } else if (ty == 4) {
            int32_t mx = (int16_t)lpx_g16(ev + 24), my = (int16_t)lpx_g16(ev + 26);
            ctx.press_idx = -1; ctx.focus_idx = -1;
            for (int32_t i = 0; i < prog->node_count; i++) {
                int32_t k = prog->nodes[i].kind; LpRect r = prog->nodes[i].rect;
                if ((k == LP_BUTTON || k == LP_INPUT || k == LP_CHECKBOX || k == LP_SLIDER ||
                     k == LP_TEXTAREA || k == LP_TAB || k == LP_LIST) &&
                    mx >= r.left && mx < r.right && my >= r.top && my < r.bottom) {
                    if (k == LP_SLIDER) {
                        ctx.drag_slider = i;
                        int32_t tw = (r.right - r.left) - 12;
                        prog->nodes[i].value = tw > 0 ? lp_clamp(((mx - (r.left + 6)) * 100) / tw, 0, 100) : 0;
                    } else if (k == LP_TAB) {
                        int32_t cnt = lp_split_cnt(prog->nodes[i].text), w = r.right - r.left;
                        if (w > 0 && cnt > 0) prog->nodes[i].value = lp_clamp(((mx - r.left) * cnt) / w, 0, cnt - 1);
                        if (prog->nodes[i].event_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                    } else if (k == LP_LIST) {
                        int32_t cnt = lp_split_cnt(prog->nodes[i].text);
                        prog->nodes[i].value = lp_clamp((my - r.top - 3) / 20, 0, cnt > 0 ? cnt - 1 : 0);
                        ctx.focus_idx = i;
                        if (prog->nodes[i].event_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                    } else {
                        ctx.press_idx = i;
                        if (k == LP_INPUT || k == LP_TEXTAREA) ctx.focus_idx = i;
                    }
                    break;
                }
            }
            lp_paint(&ctx);
        } else if (ty == 5) {
            if (ctx.drag_slider >= 0) {
                int32_t si = ctx.drag_slider; ctx.drag_slider = -1;
                if (prog->nodes[si].event_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->nodes[si].event_fn_idx, NULL, 0, NULL, 0);
                lp_paint(&ctx); continue;
            }
            int32_t pr = ctx.press_idx; ctx.press_idx = -1;
            if (pr >= 0) {
                if (prog->nodes[pr].kind == LP_CHECKBOX) prog->nodes[pr].checked = !prog->nodes[pr].checked;
                if (prog->nodes[pr].event_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->nodes[pr].event_fn_idx, NULL, 0, NULL, 0);
            }
            lp_paint(&ctx);
        } else if (ty == 2 && ctx.focus_idx >= 0) {
            uint8_t kc = ev[1]; uint16_t st = lpx_g16(ev + 28);
            uint32_t ks = (st & 1u) ? ctx.keymap[(size_t)kc * 2u + 1u] : ctx.keymap[(size_t)kc * 2u];
            if (prog->nodes[ctx.focus_idx].kind == LP_LIST) {
                int32_t cnt = lp_split_cnt(prog->nodes[ctx.focus_idx].text);
                if (ks == 0xFF52u && prog->nodes[ctx.focus_idx].value > 0) prog->nodes[ctx.focus_idx].value--;
                else if (ks == 0xFF54u && prog->nodes[ctx.focus_idx].value + 1 < cnt) prog->nodes[ctx.focus_idx].value++;
                if (prog->nodes[ctx.focus_idx].event_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->nodes[ctx.focus_idx].event_fn_idx, NULL, 0, NULL, 0);
                lp_paint(&ctx);
            } else if (prog->nodes[ctx.focus_idx].kind == LP_INPUT || prog->nodes[ctx.focus_idx].kind == LP_TEXTAREA) {
                char *b = prog->nodes[ctx.focus_idx].text; size_t bl = strlen(b);
                if (ks == 0xFF08u && bl > 0) b[bl - 1u] = '\0';
                else if (ks == 0xFF0Du && prog->nodes[ctx.focus_idx].kind == LP_TEXTAREA && bl + 1u < LP_TEXT_CAP) { b[bl] = '\n'; b[bl + 1u] = '\0'; }
                else if (ks >= 0x20u && ks <= 0x7Eu && bl + 1u < LP_TEXT_CAP) { b[bl] = (char)ks; b[bl + 1u] = '\0'; }
                lp_paint(&ctx);
            }
        }
    }
    int rc = prog->exit_code;
    close(ctx.fd); lp_prog_destroy(prog);
    return rc;
}
#endif
