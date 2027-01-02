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

#ifndef _WIN32
#include "embedded_std.h"
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "ui_cairo_linux.h"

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
#define LP_TABLE    12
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
    uint32_t win_flags;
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
        raw = embedded_std_materialize(emb, &len);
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
    else if (str_eq_cstr(n->kind, "table"))    nd->kind = LP_TABLE;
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
            {
                unsigned int wf = CZ_WF_DEFAULT;
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "style")) && (pr->kind == CZI_VAL_STRING || pr->kind == CZI_VAL_IDENT)) {
                    wf = cz_win_flags_from_style(cz_win_style_from_str(pr->str_val.data, pr->str_val.len));
                }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "resize")) && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_RESIZE; else wf &= ~CZ_WF_RESIZE; }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "minimize")) && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_MINIMIZE; else wf &= ~CZ_WF_MINIMIZE; }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "maximize")) && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_MAXIMIZE; else wf &= ~CZ_WF_MAXIMIZE; }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "close")) && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_CLOSE; else wf &= ~CZ_WF_CLOSE; }
                if ((pr = czi_find_prop(wd->props, wd->prop_count, "topmost")) && pr->kind == CZI_VAL_BOOL) { if (pr->bool_val) wf |= CZ_WF_TOPMOST; else wf &= ~CZ_WF_TOPMOST; }
                p->win_flags = wf;
            }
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
            case IR_NOP: case IR_LABEL: case IR_ASM: case IR_FENCE: break;
            case IR_TRAP: free(offs); free(mem); return false;
            case IR_SIMD_DOT_F32: {
                const float *pa = (const float *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL);
                const float *pb = (const float *)(uintptr_t)lvm_rd(mem + offs[ins->b], NULL);
                size_t n = (size_t)lvm_rd(mem + offs[ins->args[0]], fn->slots[ins->args[0]].type);
                float sum = 0.0f;
                if (pa && pb) { for (size_t i = 0; i < n; i++) sum += pa[i] * pb[i]; }
                memcpy(mem + offs[ins->dst], &sum, 4);
                break;
            }
            case IR_SIMD_DOT_F64: {
                const double *pa = (const double *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL);
                const double *pb = (const double *)(uintptr_t)lvm_rd(mem + offs[ins->b], NULL);
                size_t n = (size_t)lvm_rd(mem + offs[ins->args[0]], fn->slots[ins->args[0]].type);
                double sum = 0.0;
                if (pa && pb) { for (size_t i = 0; i < n; i++) sum += pa[i] * pb[i]; }
                memcpy(mem + offs[ins->dst], &sum, 8);
                break;
            }
            case IR_SIMD_BLEND_PREMUL: {
                uint8_t *pd = (uint8_t *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL);
                const uint8_t *ps = (const uint8_t *)(uintptr_t)lvm_rd(mem + offs[ins->b], NULL);
                size_t n = (size_t)lvm_rd(mem + offs[ins->args[0]], fn->slots[ins->args[0]].type);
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
            case IR_ATOMIC_LOAD: memcpy(mem + offs[ins->dst], (const void *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL), lvm_sz(ins->type)); break;
            case IR_ATOMIC_STORE: memcpy((void *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL), mem + offs[ins->b], lvm_sz(ins->src_type)); break;
            case IR_ATOMIC_FAA: {
                uint8_t *ptr = (uint8_t *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL);
                if (ptr) {
                    size_t sz = lvm_sz(ins->type);
                    uint64_t oldv = 0, addv = lvm_rd(mem + offs[ins->b], ins->type);
                    memcpy(&oldv, ptr, sz);
                    memcpy(mem + offs[ins->dst], &oldv, sz);
                    uint64_t newv = oldv + addv;
                    memcpy(ptr, &newv, sz);
                }
                break;
            }
            case IR_ATOMIC_CAS: {
                uint8_t *ptr = (uint8_t *)(uintptr_t)lvm_rd(mem + offs[ins->a], NULL);
                if (ptr) {
                    size_t sz = lvm_sz(ins->type);
                    uint64_t oldv = 0, expv = lvm_rd(mem + offs[ins->b], ins->type);
                    uint64_t desv = lvm_rd(mem + offs[ins->args[0]], ins->type);
                    memcpy(&oldv, ptr, sz);
                    memcpy(mem + offs[ins->dst], &oldv, sz);
                    if (oldv == expv) memcpy(ptr, &desv, sz);
                }
                break;
            }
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
            case IR_ADDR_FN: { uint64_t z = 0; memcpy(mem + offs[ins->dst], &z, 8); break; }
            case IR_CALL_IND: { uint64_t z = 0; if (ins->dst >= 0) memcpy(mem + offs[ins->dst], &z, 8); break; }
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
    uint32_t bg = dark ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT, fg = dark ? CZ_UI_FG_DARK : CZ_UI_FG_LIGHT;
    uint32_t bbg = dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT, acc = CZ_UI_ACCENT, brd = dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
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
            uint32_t f = dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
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

static void lp_cairo_paint(const CzCairoApi *ca, void *cr, LpCtx *c) {
    const LpProg *p = c->prog;
    if (!p) return;
    int dark = p->dark_theme;
    uint32_t bg_rgb     = dark ? CZ_UI_BG_DARK        : CZ_UI_BG_LIGHT;
    uint32_t fg_rgb     = dark ? CZ_UI_FG_DARK        : CZ_UI_FG_LIGHT;
    uint32_t btn_rgb    = dark ? CZ_UI_BTN_BG_DARK    : CZ_UI_BTN_BG_LIGHT;
    uint32_t btnhv_rgb  = dark ? CZ_UI_BTN_HV_DARK    : CZ_UI_BTN_HV_LIGHT;
    uint32_t inp_rgb    = dark ? CZ_UI_INP_BG_DARK    : CZ_UI_INP_BG_LIGHT;
    uint32_t border_rgb = dark ? CZ_UI_BORDER_DARK    : CZ_UI_BORDER_LIGHT;
    uint32_t tabact_rgb = dark ? CZ_UI_TAB_ACT_DARK   : CZ_UI_TAB_ACT_LIGHT;
    uint32_t tabidl_rgb = dark ? CZ_UI_BAR_DARK       : CZ_UI_TAB_IDLE_LIGHT;
    uint32_t acc_rgb    = CZ_UI_ACCENT;

    ca->push_group(cr);
    ca->set_antialias(cr, 4); /* CAIRO_ANTIALIAS_BEST / GOOD */
    cz_cairo_fill_rect(ca, cr, 0.0, 0.0, (double)c->win_w, (double)c->win_h, bg_rgb);
    for (int32_t i = 0; i < p->node_count; i++) {
        const LpNode *n = &p->nodes[i];
        double x = (double)n->rect.left, y = (double)n->rect.top;
        double w = (double)(n->rect.right - n->rect.left), h = (double)(n->rect.bottom - n->rect.top);
        if (w <= 0.0 || h <= 0.0) continue;
        if (n->kind == LP_LABEL) {
            uint32_t tc = (n->color_rgb != 0xFFFFFFFFu) ? (n->color_rgb & 0xFFFFFFu) : fg_rgb;
            double fs = (double)(n->font_size > 0 ? n->font_size : 14);
            cz_cairo_text(ca, cr, n->text, x, y, w, h, fs, n->font_bold, tc, 0);
        } else if (n->kind == LP_BUTTON) {
            uint32_t fill = (i == c->press_idx) ? acc_rgb : ((i == c->hover_idx) ? btnhv_rgb : btn_rgb);
            uint32_t brd  = (i == c->press_idx) ? acc_rgb : border_rgb;
            uint32_t tc   = (i == c->press_idx) ? CZ_UI_ACCENT_TEXT : fg_rgb;
            cz_cairo_round_rect(ca, cr, x, y, w, h, (double)CZ_UI_RADIUS_BTN, fill, 1, brd, 1.0);
            cz_cairo_text(ca, cr, n->text, x + 6.0, y, w - 12.0, h, 12.5, 1, tc, 1);
        } else if (n->kind == LP_INPUT) {
            int foc = (i == c->focus_idx);
            cz_cairo_round_rect(ca, cr, x, y, w, h, (double)CZ_UI_RADIUS_INPUT, inp_rgb, 1, foc ? acc_rgb : border_rgb, foc ? 2.0 : 1.0);
            char tmp[LP_TEXT_CAP + 2];
            size_t tl = strlen(n->text); if (tl >= LP_TEXT_CAP) tl = LP_TEXT_CAP - 1u;
            memcpy(tmp, n->text, tl);
            if (foc && tl < LP_TEXT_CAP) tmp[tl++] = '|';
            tmp[tl] = '\0';
            cz_cairo_text(ca, cr, tmp, x + 10.0, y, w - 20.0, h, 12.5, 0, fg_rgb, 0);
        } else if (n->kind == LP_CHECKBOX) {
            double cy = y + h * 0.5, bx = x + 2.0, by = cy - 9.0;
            uint32_t cf = n->checked ? acc_rgb : (dark ? btn_rgb : CZ_UI_INP_BG_LIGHT);
            cz_cairo_round_rect(ca, cr, bx, by, 18.0, 18.0, (double)CZ_UI_RADIUS_CHECK, cf, 1, n->checked ? acc_rgb : border_rgb, 1.0);
            if (n->checked) cz_cairo_checkmark(ca, cr, bx, by, CZ_UI_ACCENT_TEXT);
            cz_cairo_text(ca, cr, n->text, x + 28.0, y, w - 28.0, h, 12.5, 0, fg_rgb, 0);
        } else if (n->kind == LP_PROGRESS) {
            int32_t pct = lp_clamp(n->value, 0, 100);
            cz_cairo_round_rect(ca, cr, x, y + 3.0, w, h - 6.0, (double)CZ_UI_RADIUS_PROG, btn_rgb, 1, border_rgb, 1.0);
            double fw = ((w - 5.0) * (double)pct) / 100.0;
            if (fw > 2.0) cz_cairo_round_rect(ca, cr, x + 2.5, y + 5.0, fw, h - 10.0, 3.0, acc_rgb, 1, 0u, 0.0);
        } else if (n->kind == LP_SLIDER) {
            int32_t pct = lp_clamp(n->value, 0, 100);
            double cy = y + h * 0.5, tw = (w > 14.0) ? (w - 14.0) : w;
            double kx = x + 7.0 + (tw * (double)pct) / 100.0;
            cz_cairo_round_rect(ca, cr, x + 7.0, cy - 3.0, tw, 6.0, 3.0, dark ? btnhv_rgb : btn_rgb, 1, 0u, 0.0);
            if (kx > x + 7.0) cz_cairo_round_rect(ca, cr, x + 7.0, cy - 3.0, kx - (x + 7.0), 6.0, 3.0, acc_rgb, 1, 0u, 0.0);
            cz_cairo_circle(ca, cr, kx, cy, 7.0, CZ_UI_ACCENT_TEXT, acc_rgb, 2.0);
        } else if (n->kind == LP_TEXTAREA || n->kind == LP_LIST || n->kind == LP_TABLE) {
            int foc = (i == c->focus_idx);
            cz_cairo_round_rect(ca, cr, x, y, w, h, (double)CZ_UI_RADIUS_AREA, inp_rgb, 1, foc ? acc_rgb : border_rgb, foc ? 2.0 : 1.0);
            if (n->kind == LP_TABLE) {
                int32_t rcnt = 1;
                for (size_t si = 0; n->text[si]; si++) if (n->text[si] == '\n') rcnt++;
                int32_t body_cnt = rcnt > 1 ? rcnt - 1 : 0;
                int32_t sel = lp_clamp(n->value, 0, body_cnt > 0 ? body_cnt - 1 : 0);
                double rh = (double)CZ_UI_LIST_ROW_H;
                const char *nl0 = strchr(n->text, '\n');
                size_t hl = nl0 ? (size_t)(nl0 - n->text) : strlen(n->text);
                char hbuf[LP_TEXT_CAP]; lp_copy(hbuf, sizeof(hbuf), n->text, hl);
                int32_t cols = 1;
                for (size_t ci = 0; hbuf[ci]; ci++) if (hbuf[ci] == '|') cols++;
                double cw_col = (w - 4.0) / (double)cols;
                cz_cairo_fill_rect(ca, cr, x + 2.0, y + 2.0, w - 4.0, rh, dark ? btnhv_rgb : btn_rgb);
                for (int32_t ci = 0; ci < cols; ci++) {
                    const char *cp = NULL; int32_t cl = lp_split_get(hbuf, ci, &cp);
                    char cell[LP_TEXT_CAP]; lp_copy(cell, sizeof(cell), cp, (size_t)cl);
                    cz_cairo_text(ca, cr, cell, x + 6.0 + (double)ci * cw_col, y + 2.0, cw_col - 8.0, rh, 11.5, 1, fg_rgb, 0);
                    if (ci > 0) cz_cairo_fill_rect(ca, cr, x + 2.0 + (double)ci * cw_col, y + 2.0, 1.0, h - 4.0, border_rgb);
                }
                const char *rp = nl0 ? (nl0 + 1) : NULL;
                for (int32_t ri = 0; rp && ri < body_cnt && y + 2.0 + rh * (double)(ri + 1) < y + h - 3.0; ri++) {
                    const char *nln = strchr(rp, '\n');
                    size_t rl = nln ? (size_t)(nln - rp) : strlen(rp);
                    char rbuf[LP_TEXT_CAP]; lp_copy(rbuf, sizeof(rbuf), rp, rl);
                    double ry = y + 2.0 + rh * (double)(ri + 1);
                    double rlh = (ry + rh > y + h - 2.0) ? ((y + h - 2.0) - ry) : rh;
                    uint32_t tc = fg_rgb;
                    if (ri == sel) { cz_cairo_fill_rect(ca, cr, x + 2.0, ry, w - 4.0, rlh, acc_rgb); tc = CZ_UI_ACCENT_TEXT; }
                    else if ((ri & 1) == 1) { cz_cairo_fill_rect(ca, cr, x + 2.0, ry, w - 4.0, rlh, dark ? 0x162033u : 0xF1F5F9u); }
                    for (int32_t ci = 0; ci < cols; ci++) {
                        const char *cp = NULL; int32_t cl = lp_split_get(rbuf, ci, &cp);
                        char cell[LP_TEXT_CAP]; lp_copy(cell, sizeof(cell), cp, (size_t)cl);
                        cz_cairo_text(ca, cr, cell, x + 6.0 + (double)ci * cw_col, ry, cw_col - 8.0, rlh, 11.5, 0, tc, 0);
                    }
                    rp = nln ? (nln + 1) : NULL;
                }
            } else if (n->kind == LP_LIST) {
                int32_t cnt = lp_split_cnt(n->text), sel = lp_clamp(n->value, 0, cnt > 0 ? cnt - 1 : 0);
                double rh = (double)CZ_UI_LIST_ROW_H;
                for (int32_t li = 0; li < cnt && y + 3.0 + (double)li * rh < y + h - 3.0; li++) {
                    double ly = y + 3.0 + (double)li * rh;
                    double lh = (ly + rh > y + h - 2.0) ? ((y + h - 2.0) - ly) : rh;
                    uint32_t tc = fg_rgb;
                    if (li == sel) { cz_cairo_round_rect(ca, cr, x + 3.0, ly, w - 6.0, lh, 3.0, acc_rgb, 1, 0u, 0.0); tc = CZ_UI_ACCENT_TEXT; }
                    const char *sp = NULL; int32_t sl = lp_split_get(n->text, li, &sp);
                    char tmp[LP_TEXT_CAP]; lp_copy(tmp, sizeof(tmp), sp, (size_t)sl);
                    cz_cairo_text(ca, cr, tmp, x + 10.0, ly, w - 20.0, lh, 12.0, 0, tc, 0);
                }
            } else {
                cz_cairo_text(ca, cr, n->text, x + 8.0, y + 6.0, w - 16.0, h - 10.0, 12.0, 0, fg_rgb, 2);
            }
        } else if (n->kind == LP_TAB) {
            int32_t cnt = lp_split_cnt(n->text), sel = lp_clamp(n->value, 0, cnt > 0 ? cnt - 1 : 0);
            double tw = w / (double)(cnt > 0 ? cnt : 1);
            for (int32_t ti = 0; ti < cnt; ti++) {
                double tx = x + (double)ti * tw, cwt = (ti == cnt - 1) ? ((x + w) - tx) : tw;
                cz_cairo_fill_rect(ca, cr, tx, y, cwt, h, (ti == sel) ? tabact_rgb : tabidl_rgb);
                if (ti == sel) cz_cairo_fill_rect(ca, cr, tx, y + h - 2.5, cwt, 2.5, acc_rgb);
                const char *sp = NULL; int32_t sl = lp_split_get(n->text, ti, &sp);
                char tmp[LP_TEXT_CAP]; lp_copy(tmp, sizeof(tmp), sp, (size_t)sl);
                cz_cairo_text(ca, cr, tmp, tx + 4.0, y, cwt - 8.0, h, 12.0, (ti == sel), fg_rgb, 1);
            }
        }
    }
    ca->pop_group_to_source(cr);
    ca->paint(cr);
}

static int lp_run_cairo_gui(LpCtx *ctx) {
    CzCairoApi ca; memset(&ca, 0, sizeof(ca));
    if (!cz_cairo_load(&ca)) return -1;
    void *dpy = ca.XOpenDisplay(NULL);
    if (!dpy) { dlclose(ca.xlib); dlclose(ca.cairo); return -1; }
    int scr = ca.XDefaultScreen(dpy);
    LpProg *prog = ctx->prog;
    ctx->win_w = prog->width; ctx->win_h = prog->height;
    unsigned long win = ca.XCreateSimpleWindow(dpy, ca.XRootWindow(dpy, scr), 0, 0,
        (unsigned int)ctx->win_w, (unsigned int)ctx->win_h, 0, 0, prog->dark_theme ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT);
    ca.XSelectInput(dpy, win, CZ_X_EVENT_MASK);
    if (prog->title[0]) ca.XStoreName(dpy, win, prog->title);
    {
        uint32_t px[32 * 32];
        cz_ui_fill_default_icon32(px);
        cz_cairo_set_window_icon(&ca, dpy, win, px);
        cz_cairo_apply_window_hints(&ca, dpy, win, prog->win_flags, ctx->win_w, ctx->win_h);
    }
    unsigned long wm_del = ca.XInternAtom(dpy, "WM_DELETE_WINDOW", 0);
    ca.XSetWMProtocols(dpy, win, &wm_del, 1);
    void *surf = ca.xlib_surface_create(dpy, win, ca.XDefaultVisual(dpy, scr), ctx->win_w, ctx->win_h);
    void *cr = surf ? ca.create(surf) : NULL;
    if (!surf || !cr) {
        if (cr) ca.destroy(cr);
        if (surf) ca.surface_destroy(surf);
        ca.XCloseDisplay(dpy); dlclose(ca.xlib); dlclose(ca.cairo); return -1;
    }
    lp_relayout(ctx);
    if (prog->on_load_fn_idx >= 0) lvm_exec(ctx, (uint32_t)prog->on_load_fn_idx, NULL, 0, NULL, 0);
    ca.XMapWindow(dpy, win); ca.XFlush(dpy);
    int xfd = ca.XConnectionNumber(dpy);
    while (!prog->exit_requested) {
        if (!ca.XPending(dpy) && prog->on_timer_fn_idx >= 0) {
            struct pollfd pfd = { xfd, POLLIN, 0 };
            int prc = poll(&pfd, 1, prog->tick_ms >= 16 ? prog->tick_ms : 250);
            if (prc == 0) { lvm_exec(ctx, (uint32_t)prog->on_timer_fn_idx, NULL, 0, NULL, 0); lp_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf); ca.XFlush(dpy); continue; }
            if (prc < 0) break;
        }
        CzXEvent ev; memset(&ev, 0, sizeof(ev));
        ca.XNextEvent(dpy, &ev);
        if (ev.type == CZ_X_EXPOSE) { lp_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf); }
        else if (ev.type == CZ_X_CONFIGURE) {
            if (ev.conf.width > 0 && ev.conf.height > 0) {
                ctx->win_w = ev.conf.width; ctx->win_h = ev.conf.height;
                ca.xlib_surface_set_size(surf, ctx->win_w, ctx->win_h);
                lp_relayout(ctx); lp_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
            }
        } else if (ev.type == CZ_X_CLIENT_MESSAGE && (unsigned long)ev.cli.l[0] == wm_del) {
            if (cz_win_effective_flags(prog->win_flags) & CZ_WF_CLOSE) break;
        }
        else if (ev.type == CZ_X_MOTION_NOTIFY) {
            int32_t mx = ev.key.x, my = ev.key.y;
            if (ctx->drag_slider >= 0) {
                LpRect r = prog->nodes[ctx->drag_slider].rect;
                int32_t tw = (r.right - r.left) - 14;
                prog->nodes[ctx->drag_slider].value = tw > 0 ? lp_clamp(((mx - (r.left + 7)) * 100) / tw, 0, 100) : 0;
                lp_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
            } else {
                int32_t hv = -1;
                for (int32_t i = 0; i < prog->node_count; i++) {
                    int32_t k = prog->nodes[i].kind; LpRect r = prog->nodes[i].rect;
                    if ((k == LP_BUTTON || k == LP_CHECKBOX || k == LP_SLIDER || k == LP_TAB || k == LP_LIST || k == LP_TABLE) &&
                        mx >= r.left && mx < r.right && my >= r.top && my < r.bottom) { hv = i; break; }
                }
                if (hv != ctx->hover_idx) { ctx->hover_idx = hv; lp_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf); }
            }
        } else if (ev.type == CZ_X_BUTTON_PRESS) {
            int32_t mx = ev.key.x, my = ev.key.y;
            ctx->press_idx = -1; ctx->focus_idx = -1;
            for (int32_t i = 0; i < prog->node_count; i++) {
                int32_t k = prog->nodes[i].kind; LpRect r = prog->nodes[i].rect;
                if ((k == LP_BUTTON || k == LP_INPUT || k == LP_CHECKBOX || k == LP_SLIDER ||
                     k == LP_TEXTAREA || k == LP_TAB || k == LP_LIST || k == LP_TABLE) &&
                    mx >= r.left && mx < r.right && my >= r.top && my < r.bottom) {
                    if (k == LP_SLIDER) {
                        ctx->drag_slider = i; int32_t tw = (r.right - r.left) - 14;
                        prog->nodes[i].value = tw > 0 ? lp_clamp(((mx - (r.left + 7)) * 100) / tw, 0, 100) : 0;
                    } else if (k == LP_TAB) {
                        int32_t cnt = lp_split_cnt(prog->nodes[i].text), w = r.right - r.left;
                        if (w > 0 && cnt > 0) prog->nodes[i].value = lp_clamp(((mx - r.left) * cnt) / w, 0, cnt - 1);
                        if (prog->nodes[i].event_fn_idx >= 0) lvm_exec(ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                    } else if (k == LP_TABLE) {
                        int32_t body_cnt = 0;
                        for (size_t si = 0; prog->nodes[i].text[si]; si++) if (prog->nodes[i].text[si] == '\n') body_cnt++;
                        if (my > r.top + 2 + CZ_UI_LIST_ROW_H && body_cnt > 0) {
                            prog->nodes[i].value = lp_clamp((my - r.top - 2 - CZ_UI_LIST_ROW_H) / CZ_UI_LIST_ROW_H, 0, body_cnt - 1);
                            ctx->focus_idx = i;
                            if (prog->nodes[i].event_fn_idx >= 0) lvm_exec(ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                        }
                    } else if (k == LP_LIST) {
                        int32_t cnt = lp_split_cnt(prog->nodes[i].text);
                        prog->nodes[i].value = lp_clamp((my - r.top - 3) / CZ_UI_LIST_ROW_H, 0, cnt > 0 ? cnt - 1 : 0);
                        ctx->focus_idx = i;
                        if (prog->nodes[i].event_fn_idx >= 0) lvm_exec(ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                    } else {
                        ctx->press_idx = i;
                        if (k == LP_INPUT || k == LP_TEXTAREA) ctx->focus_idx = i;
                    }
                    break;
                }
            }
            lp_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
        } else if (ev.type == CZ_X_BUTTON_RELEASE) {
            if (ctx->drag_slider >= 0) {
                int32_t si = ctx->drag_slider; ctx->drag_slider = -1;
                if (prog->nodes[si].event_fn_idx >= 0) lvm_exec(ctx, (uint32_t)prog->nodes[si].event_fn_idx, NULL, 0, NULL, 0);
            } else if (ctx->press_idx >= 0) {
                int32_t pr = ctx->press_idx; ctx->press_idx = -1;
                if (prog->nodes[pr].kind == LP_CHECKBOX) prog->nodes[pr].checked = !prog->nodes[pr].checked;
                if (prog->nodes[pr].event_fn_idx >= 0) lvm_exec(ctx, (uint32_t)prog->nodes[pr].event_fn_idx, NULL, 0, NULL, 0);
            }
            lp_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
        } else if (ev.type == CZ_X_KEY_PRESS && ctx->focus_idx >= 0) {
            char buf[32]; unsigned long ks = 0;
            int n = ca.XLookupString(&ev.key, buf, (int)sizeof(buf) - 1, &ks, NULL);
            if (prog->nodes[ctx->focus_idx].kind == LP_LIST) {
                int32_t cnt = lp_split_cnt(prog->nodes[ctx->focus_idx].text);
                if (ks == 0xFF52u && prog->nodes[ctx->focus_idx].value > 0) prog->nodes[ctx->focus_idx].value--;
                else if (ks == 0xFF54u && prog->nodes[ctx->focus_idx].value + 1 < cnt) prog->nodes[ctx->focus_idx].value++;
                if (prog->nodes[ctx->focus_idx].event_fn_idx >= 0) lvm_exec(ctx, (uint32_t)prog->nodes[ctx->focus_idx].event_fn_idx, NULL, 0, NULL, 0);
            } else if (prog->nodes[ctx->focus_idx].kind == LP_INPUT || prog->nodes[ctx->focus_idx].kind == LP_TEXTAREA) {
                char *b = prog->nodes[ctx->focus_idx].text; size_t bl = strlen(b);
                if (ks == 0xFF08u && bl > 0) {
                    while (bl > 0 && (((unsigned char)b[bl - 1u]) & 0xC0u) == 0x80u) bl--;
                    if (bl > 0) bl--;
                    b[bl] = '\0';
                } else if (ks == 0xFF0Du && prog->nodes[ctx->focus_idx].kind == LP_TEXTAREA && bl + 1u < LP_TEXT_CAP) {
                    b[bl++] = '\n'; b[bl] = '\0';
                } else if (n > 0 && (unsigned char)buf[0] >= 0x20u && bl + (size_t)n < LP_TEXT_CAP) {
                    memcpy(b + bl, buf, (size_t)n); b[bl + (size_t)n] = '\0';
                }
            }
            lp_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
        }
        ca.XFlush(dpy);
    }
    int rc = prog->exit_code;
    ca.destroy(cr); ca.surface_destroy(surf); ca.XCloseDisplay(dpy);
    dlclose(ca.xlib); dlclose(ca.cairo);
    return rc;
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
                if (k == LP_PROGRESS || k == LP_SLIDER || k == LP_TAB || k == LP_LIST || k == LP_TABLE)
                    printf("PREVIEW_VAL:%s=%d\n", prog->nodes[i].id_name, prog->nodes[i].value);
            }
        }
        printf("PREVIEW_OK:platform=linux,nodes=%d,handlers=%d\n", prog->node_count, fired);
        int rc = prog->exit_requested ? prog->exit_code : 0;
        lp_prog_destroy(prog); return rc;
    }

    int cairo_rc = lp_run_cairo_gui(&ctx);
    if (cairo_rc >= 0) { lp_prog_destroy(prog); return cairo_rc; }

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
    {
        uint32_t ic_atom = lpx_atom(&ctx, "_NET_WM_ICON");
        if (ic_atom) {
            uint32_t px[32 * 32];
            cz_ui_fill_default_icon32(px);
            uint8_t req[24u + (2u + 32u * 32u) * 4u];
            memset(req, 0, 24u);
            req[0] = 18; lpx_u16(req + 2, (uint16_t)(sizeof(req) / 4u));
            lpx_u32(req + 4, ctx.win_id); lpx_u32(req + 8, ic_atom); lpx_u32(req + 12, 6u /* CARDINAL */);
            req[16] = 32; lpx_u32(req + 20, 2u + 32u * 32u);
            lpx_u32(req + 24, 32u); lpx_u32(req + 28, 32u);
            for (int i = 0; i < 32 * 32; i++) lpx_u32(req + 32u + (size_t)i * 4u, px[i]);
            (void)lpx_wr(ctx.fd, req, sizeof(req));
        }
        unsigned int wf = cz_win_effective_flags(prog->win_flags);
        if (wf != CZ_WF_DEFAULT) {
            unsigned int funcs = 0u, decor = 0u, st = cz_win_get_style(wf);
            cz_win_to_motif_hints(wf, &funcs, &decor);
            uint32_t m_atom = lpx_atom(&ctx, "_MOTIF_WM_HINTS");
            if (m_atom) {
                uint8_t mr[24u + 20u]; memset(mr, 0, sizeof(mr));
                mr[0] = 18; lpx_u16(mr + 2, (uint16_t)(sizeof(mr) / 4u));
                lpx_u32(mr + 4, ctx.win_id); lpx_u32(mr + 8, m_atom); lpx_u32(mr + 12, m_atom);
                mr[16] = 32; lpx_u32(mr + 20, 5u);
                lpx_u32(mr + 24, 3u); lpx_u32(mr + 28, funcs); lpx_u32(mr + 32, decor);
                (void)lpx_wr(ctx.fd, mr, sizeof(mr));
            }
            if (!(wf & CZ_WF_RESIZE)) {
                uint32_t nh = lpx_atom(&ctx, "WM_NORMAL_HINTS"), sh = lpx_atom(&ctx, "WM_SIZE_HINTS");
                if (nh && sh) {
                    uint8_t sr[24u + 72u]; memset(sr, 0, sizeof(sr));
                    sr[0] = 18; lpx_u16(sr + 2, (uint16_t)(sizeof(sr) / 4u));
                    lpx_u32(sr + 4, ctx.win_id); lpx_u32(sr + 8, nh); lpx_u32(sr + 12, sh);
                    sr[16] = 32; lpx_u32(sr + 20, 18u);
                    lpx_u32(sr + 24, 16u | 32u);
                    lpx_u32(sr + 24u + 20u, (uint32_t)ctx.win_w); lpx_u32(sr + 24u + 24u, (uint32_t)ctx.win_h);
                    lpx_u32(sr + 24u + 28u, (uint32_t)ctx.win_w); lpx_u32(sr + 24u + 32u, (uint32_t)ctx.win_h);
                    (void)lpx_wr(ctx.fd, sr, sizeof(sr));
                }
            }
            if (st == CZ_WIN_STYLE_FIXED_DIALOG || st == CZ_WIN_STYLE_DIALOG ||
                st == CZ_WIN_STYLE_RESIZE_DIALOG || st == CZ_WIN_STYLE_TOOL) {
                uint32_t wt = lpx_atom(&ctx, "_NET_WM_WINDOW_TYPE");
                uint32_t wv = lpx_atom(&ctx, (st == CZ_WIN_STYLE_TOOL) ? "_NET_WM_WINDOW_TYPE_UTILITY" : "_NET_WM_WINDOW_TYPE_DIALOG");
                if (wt && wv) {
                    uint8_t wr[28]; memset(wr, 0, sizeof(wr));
                    wr[0] = 18; lpx_u16(wr + 2, 7u);
                    lpx_u32(wr + 4, ctx.win_id); lpx_u32(wr + 8, wt); lpx_u32(wr + 12, 4u);
                    wr[16] = 32; lpx_u32(wr + 20, 1u); lpx_u32(wr + 24, wv);
                    (void)lpx_wr(ctx.fd, wr, sizeof(wr));
                }
            }
            if (wf & CZ_WF_TOPMOST) {
                uint32_t ws = lpx_atom(&ctx, "_NET_WM_STATE"), wv = lpx_atom(&ctx, "_NET_WM_STATE_ABOVE");
                if (ws && wv) {
                    uint8_t wr[28]; memset(wr, 0, sizeof(wr));
                    wr[0] = 18; lpx_u16(wr + 2, 7u);
                    lpx_u32(wr + 4, ctx.win_id); lpx_u32(wr + 8, ws); lpx_u32(wr + 12, 4u);
                    wr[16] = 32; lpx_u32(wr + 20, 1u); lpx_u32(wr + 24, wv);
                    (void)lpx_wr(ctx.fd, wr, sizeof(wr));
                }
            }
        }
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
        else if (ty == 33 && lpx_g32(ev + 12) == ctx.wm_del) {
            if (cz_win_effective_flags(prog->win_flags) & CZ_WF_CLOSE) break;
        }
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
                     k == LP_TEXTAREA || k == LP_TAB || k == LP_LIST || k == LP_TABLE) &&
                    mx >= r.left && mx < r.right && my >= r.top && my < r.bottom) {
                    if (k == LP_SLIDER) {
                        ctx.drag_slider = i;
                        int32_t tw = (r.right - r.left) - 12;
                        prog->nodes[i].value = tw > 0 ? lp_clamp(((mx - (r.left + 6)) * 100) / tw, 0, 100) : 0;
                    } else if (k == LP_TAB) {
                        int32_t cnt = lp_split_cnt(prog->nodes[i].text), w = r.right - r.left;
                        if (w > 0 && cnt > 0) prog->nodes[i].value = lp_clamp(((mx - r.left) * cnt) / w, 0, cnt - 1);
                        if (prog->nodes[i].event_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                    } else if (k == LP_TABLE) {
                        int32_t body_cnt = 0;
                        for (size_t si = 0; prog->nodes[i].text[si]; si++) if (prog->nodes[i].text[si] == '\n') body_cnt++;
                        if (my > r.top + 2 + CZ_UI_LIST_ROW_H && body_cnt > 0) {
                            prog->nodes[i].value = lp_clamp((my - r.top - 2 - CZ_UI_LIST_ROW_H) / CZ_UI_LIST_ROW_H, 0, body_cnt - 1);
                            ctx.focus_idx = i;
                            if (prog->nodes[i].event_fn_idx >= 0) lvm_exec(&ctx, (uint32_t)prog->nodes[i].event_fn_idx, NULL, 0, NULL, 0);
                        }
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
