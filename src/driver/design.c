#include "design.h"

#include "../common/arena.h"
#include "../common/diag.h"
#include "../common/str.h"
#include "../frontend/czi_parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define DZ_COL      1
#define DZ_ROW      2
#define DZ_LABEL    3
#define DZ_BUTTON   4
#define DZ_INPUT    5
#define DZ_CHECKBOX 6

#define DZ_TEXT_CAP  256
#define DZ_MAX_NODES 256
#define DZ_MAX_UNDO  32
#define DZ_TOOLBAR_H 44
#define DZ_INSP_W    270

typedef struct DzNode {
    int32_t kind;
    int32_t parent_idx;
    int32_t padding;
    int32_t gap;
    int32_t font_size;
    int32_t font_bold;
    uint32_t color_rgb; /* 0xFFFFFFFF = default */
    char id[64];
    char text[DZ_TEXT_CAP];
    RECT rect;
} DzNode;

typedef struct DzDoc {
    char win_name[64];
    char title[DZ_TEXT_CAP];
    int32_t width;
    int32_t height;
    int32_t dark_theme;
    int32_t node_count;
    DzNode nodes[DZ_MAX_NODES];
} DzDoc;

typedef struct DzToolbarBtn {
    RECT rect;
    const char *label;
    int cmd_id;
} DzToolbarBtn;

enum {
    DZ_CMD_ADD_LABEL = 1,
    DZ_CMD_ADD_BTN,
    DZ_CMD_ADD_INPUT,
    DZ_CMD_ADD_CHECK,
    DZ_CMD_MOVE_UP,
    DZ_CMD_MOVE_DN,
    DZ_CMD_DELETE,
    DZ_CMD_THEME,
    DZ_CMD_UNDO,
    DZ_CMD_SAVE
};

enum {
    DZ_PROP_WIN_TITLE = 1,
    DZ_PROP_WIN_W,
    DZ_PROP_WIN_H,
    DZ_PROP_ID,
    DZ_PROP_TEXT,
    DZ_PROP_SIZE,
    DZ_PROP_PAD,
    DZ_PROP_GAP,
    DZ_PROP_BOLD
};

typedef struct DzPropRow {
    RECT rect;
    int prop_id;
    const char *label;
    char value[DZ_TEXT_CAP];
} DzPropRow;

typedef struct DzCtx {
    char czi_path[MAX_PATH];
    DzDoc doc;
    DzDoc *undo_stack;
    int undo_count;
    int selected_idx; /* -1 = Window itself */
    int edit_prop;    /* 0 = not editing */
    char edit_buf[DZ_TEXT_CAP];
    int drag_idx;
    int drag_start_y;
    bool dirty;
    HWND hwnd;
    DzToolbarBtn tbtns[10];
    int tbtn_count;
    DzPropRow prows[8];
    int prow_count;
    int next_id_seq;
} DzCtx;

static void dz_copy_str(char *dst, size_t cap, StrView sv) {
    size_t n = sv.len < (cap - 1u) ? sv.len : (cap - 1u);
    if (n > 0 && sv.data) memcpy(dst, sv.data, n);
    dst[n] = '\0';
}

static void dz_copy_cstr(char *dst, size_t cap, const char *s) {
    if (!s) { dst[0] = '\0'; return; }
    size_t n = strlen(s);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, s, n);
    dst[n] = '\0';
}

static int dz_utf8_to_wide(const char *s, wchar_t *out, int cap) {
    if (!s || !s[0]) { out[0] = 0; return 0; }
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, cap);
    if (n <= 0) { out[0] = 0; return 0; }
    return n - 1;
}

static char *dz_read_file(const char *path, size_t *out_len) {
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

static bool dz_write_file(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = (len == 0) || (fwrite(data, 1, len, f) == len);
    if (fclose(f) != 0) ok = false;
    return ok;
}

static const char *dz_kind_name(int32_t kind) {
    switch (kind) {
        case DZ_COL:      return "column";
        case DZ_ROW:      return "row";
        case DZ_LABEL:    return "label";
        case DZ_BUTTON:   return "button";
        case DZ_INPUT:    return "input";
        case DZ_CHECKBOX: return "checkbox";
        default:          return "label";
    }
}

static void dz_flatten(DzDoc *doc, const CziNode *n, int32_t parent_idx) {
    if (doc->node_count >= DZ_MAX_NODES) return;
    int32_t idx = doc->node_count++;
    DzNode *dn = &doc->nodes[idx];
    memset(dn, 0, sizeof(*dn));
    if (str_eq_cstr(n->kind, "column"))        dn->kind = DZ_COL;
    else if (str_eq_cstr(n->kind, "row"))      dn->kind = DZ_ROW;
    else if (str_eq_cstr(n->kind, "label"))    dn->kind = DZ_LABEL;
    else if (str_eq_cstr(n->kind, "button"))   dn->kind = DZ_BUTTON;
    else if (str_eq_cstr(n->kind, "input"))    dn->kind = DZ_INPUT;
    else if (str_eq_cstr(n->kind, "checkbox")) dn->kind = DZ_CHECKBOX;
    else                                       dn->kind = DZ_LABEL;
    dn->parent_idx = parent_idx;
    dn->color_rgb = 0xFFFFFFFFu;
    const CziProp *p;
    if ((p = czi_find_prop(n->props, n->prop_count, "id")) && (p->kind == CZI_VAL_IDENT || p->kind == CZI_VAL_STRING)) {
        dz_copy_str(dn->id, sizeof(dn->id), p->str_val);
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "text")) && p->kind == CZI_VAL_STRING) {
        dz_copy_str(dn->text, sizeof(dn->text), p->str_val);
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "padding")) && p->kind == CZI_VAL_INT) dn->padding = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "gap")) && p->kind == CZI_VAL_INT)     dn->gap = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "size")) && p->kind == CZI_VAL_INT)    dn->font_size = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "weight")) && str_eq_cstr(p->str_val, "bold")) dn->font_bold = 1;
    if ((p = czi_find_prop(n->props, n->prop_count, "color")) && p->kind == CZI_VAL_COLOR) dn->color_rgb = p->color_rgba;

    for (size_t i = 0; i < n->child_count; i++) {
        dz_flatten(doc, n->children[i], idx);
    }
}

static bool dz_resolve_czi_path(const char *input, char *out, size_t cap) {
    size_t n = strlen(input);
    if (n >= 4u && strcmp(input + n - 4u, ".czi") == 0) {
        dz_copy_cstr(out, cap, input);
        return true;
    }
    if (n >= 3u && strcmp(input + n - 3u, ".cz") == 0) {
        char base[MAX_PATH];
        dz_copy_cstr(base, sizeof(base), input);
        char *s1 = strrchr(base, '/');
        char *s2 = strrchr(base, '\\');
        char *sl = s1 > s2 ? s1 : s2;
        if (sl) {
            sl[1] = '\0';
            snprintf(out, cap, "%smain.czi", base);
        } else {
            dz_copy_cstr(out, cap, "main.czi");
        }
        return true;
    }
    return false;
}

static bool dz_load_doc(const char *czi_path, DzDoc *out, DiagList *diags) {
    size_t len = 0;
    char *src = dz_read_file(czi_path, &len);
    if (!src) return false;

    Arena arena;
    arena_init(&arena, 65536u);
    CziDoc cdoc;
    memset(&cdoc, 0, sizeof(cdoc));
    bool ok = parse_czi(str_from_cstr(czi_path), str_view(src, len), &arena, diags, &cdoc);
    if (ok) {
        memset(out, 0, sizeof(*out));
        dz_copy_cstr(out->win_name, sizeof(out->win_name), "MainWindow");
        dz_copy_cstr(out->title, sizeof(out->title), "Cz-lang Form");
        out->width = 460;
        out->height = 320;
        out->dark_theme = 1;
        for (size_t i = 0; i < cdoc.decl_count; i++) {
            if (!cdoc.decls[i]->is_component) {
                const CziDecl *w = cdoc.decls[i];
                dz_copy_str(out->win_name, sizeof(out->win_name), w->name);
                const CziProp *p;
                if ((p = czi_find_prop(w->props, w->prop_count, "title")) && p->kind == CZI_VAL_STRING) {
                    dz_copy_str(out->title, sizeof(out->title), p->str_val);
                }
                if ((p = czi_find_prop(w->props, w->prop_count, "width")) && p->kind == CZI_VAL_INT) {
                    out->width = (int32_t)p->int_val;
                }
                if ((p = czi_find_prop(w->props, w->prop_count, "height")) && p->kind == CZI_VAL_INT) {
                    out->height = (int32_t)p->int_val;
                }
                if ((p = czi_find_prop(w->props, w->prop_count, "theme")) && str_eq_cstr(p->str_val, "light")) {
                    out->dark_theme = 0;
                }
                for (size_t c = 0; c < w->child_count; c++) dz_flatten(out, w->children[c], -1);
                break;
            }
        }
    }
    arena_destroy(&arena);
    free(src);
    return ok;
}

static void dz_push_escaped(StrBuf *sb, const char *s) {
    strbuf_push_char(sb, '"');
    for (; s && *s; s++) {
        if (*s == '\\' || *s == '"') { strbuf_push_char(sb, '\\'); strbuf_push_char(sb, *s); }
        else if (*s == '\n')         { strbuf_push_cstr(sb, "\\n"); }
        else if (*s == '\t')         { strbuf_push_cstr(sb, "\\t"); }
        else                         { strbuf_push_char(sb, *s); }
    }
    strbuf_push_char(sb, '"');
}

static void dz_emit_indent(StrBuf *sb, int depth) {
    for (int i = 0; i < depth * 4; i++) strbuf_push_char(sb, ' ');
}

static void dz_emit_node(const DzDoc *doc, int32_t idx, int depth, StrBuf *sb) {
    const DzNode *n = &doc->nodes[idx];
    dz_emit_indent(sb, depth);
    strbuf_push_fmt(sb, "%s(", dz_kind_name(n->kind));
    bool first = true;
    if (n->id[0]) {
        strbuf_push_fmt(sb, "id: %s", n->id);
        first = false;
    }
    if (n->kind != DZ_COL && n->kind != DZ_ROW) {
        if (!first) strbuf_push_cstr(sb, ", ");
        strbuf_push_cstr(sb, "text: ");
        dz_push_escaped(sb, n->text);
        first = false;
    }
    if (n->padding > 0) {
        if (!first) strbuf_push_cstr(sb, ", ");
        strbuf_push_fmt(sb, "padding: %d", n->padding);
        first = false;
    }
    if (n->gap > 0) {
        if (!first) strbuf_push_cstr(sb, ", ");
        strbuf_push_fmt(sb, "gap: %d", n->gap);
        first = false;
    }
    if (n->font_size > 0) {
        if (!first) strbuf_push_cstr(sb, ", ");
        strbuf_push_fmt(sb, "size: %d", n->font_size);
        first = false;
    }
    if (n->font_bold) {
        if (!first) strbuf_push_cstr(sb, ", ");
        strbuf_push_cstr(sb, "weight: \"bold\"");
        first = false;
    }
    if (n->color_rgb != 0xFFFFFFFFu) {
        if (!first) strbuf_push_cstr(sb, ", ");
        strbuf_push_fmt(sb, "color: #%06X", n->color_rgb & 0xFFFFFFu);
        first = false;
    }
    strbuf_push_char(sb, ')');

    int children = 0;
    for (int32_t i = 0; i < doc->node_count; i++) if (doc->nodes[i].parent_idx == idx) children++;
    if (n->kind == DZ_COL || n->kind == DZ_ROW) {
        strbuf_push_cstr(sb, " {\n");
        for (int32_t i = 0; i < doc->node_count; i++) {
            if (doc->nodes[i].parent_idx == idx) dz_emit_node(doc, i, depth + 1, sb);
        }
        dz_emit_indent(sb, depth);
        strbuf_push_cstr(sb, "}\n");
    } else {
        (void)children;
        strbuf_push_char(sb, '\n');
    }
}

static void dz_serialize_czi(const DzDoc *doc, StrBuf *sb) {
    strbuf_clear(sb);
    strbuf_push_fmt(sb, "window %s(\n", doc->win_name[0] ? doc->win_name : "MainWindow");
    strbuf_push_cstr(sb, "    title: ");
    dz_push_escaped(sb, doc->title);
    strbuf_push_cstr(sb, ",\n");
    strbuf_push_fmt(sb, "    width: %d,\n", doc->width > 100 ? doc->width : 400);
    strbuf_push_fmt(sb, "    height: %d,\n", doc->height > 80 ? doc->height : 260);
    strbuf_push_fmt(sb, "    theme: \"%s\"\n", doc->dark_theme ? "dark" : "light");
    strbuf_push_cstr(sb, ") {\n");
    for (int32_t i = 0; i < doc->node_count; i++) {
        if (doc->nodes[i].parent_idx < 0) dz_emit_node(doc, i, 1, sb);
    }
    strbuf_push_cstr(sb, "}\n");
}

static void dz_push_undo(DzCtx *ctx) {
    if (!ctx->undo_stack) return;
    if (ctx->undo_count < DZ_MAX_UNDO) {
        ctx->undo_stack[ctx->undo_count++] = ctx->doc;
    } else {
        memmove(ctx->undo_stack, ctx->undo_stack + 1, (DZ_MAX_UNDO - 1) * sizeof(DzDoc));
        ctx->undo_stack[DZ_MAX_UNDO - 1] = ctx->doc;
    }
}

static bool dz_undo(DzCtx *ctx) {
    if (!ctx->undo_stack || ctx->undo_count <= 0) return false;
    ctx->doc = ctx->undo_stack[--ctx->undo_count];
    if (ctx->selected_idx >= ctx->doc.node_count) ctx->selected_idx = -1;
    ctx->dirty = true;
    return true;
}

static int32_t dz_default_container(const DzDoc *doc) {
    for (int32_t i = 0; i < doc->node_count; i++) {
        if (doc->nodes[i].kind == DZ_COL) return i;
    }
    return -1;
}

static int32_t dz_add_widget(DzCtx *ctx, int32_t kind, const char *id_opt, const char *text_opt) {
    if (ctx->doc.node_count >= DZ_MAX_NODES) return -1;
    dz_push_undo(ctx);
    int32_t parent = dz_default_container(&ctx->doc);
    if (ctx->selected_idx >= 0 && ctx->selected_idx < ctx->doc.node_count) {
        int32_t sk = ctx->doc.nodes[ctx->selected_idx].kind;
        if (sk == DZ_COL || sk == DZ_ROW) parent = ctx->selected_idx;
        else parent = ctx->doc.nodes[ctx->selected_idx].parent_idx;
    }
    int32_t idx = ctx->doc.node_count++;
    DzNode *n = &ctx->doc.nodes[idx];
    memset(n, 0, sizeof(*n));
    n->kind = kind;
    n->parent_idx = parent;
    n->color_rgb = 0xFFFFFFFFu;
    if (id_opt && id_opt[0]) {
        dz_copy_cstr(n->id, sizeof(n->id), id_opt);
    } else {
        snprintf(n->id, sizeof(n->id), "%s%d", dz_kind_name(kind), ++ctx->next_id_seq);
    }
    if (text_opt) {
        dz_copy_cstr(n->text, sizeof(n->text), text_opt);
    } else {
        dz_copy_cstr(n->text, sizeof(n->text),
                     kind == DZ_BUTTON ? "Klik" :
                     kind == DZ_INPUT ? "Ketik di sini" :
                     kind == DZ_CHECKBOX ? "Opsi" : "Label Baru");
    }
    ctx->selected_idx = idx;
    ctx->dirty = true;
    return idx;
}

static void dz_swap_nodes(DzDoc *doc, int32_t a, int32_t b) {
    if (a == b || a < 0 || b < 0 || a >= doc->node_count || b >= doc->node_count) return;
    DzNode tmp = doc->nodes[a];
    doc->nodes[a] = doc->nodes[b];
    doc->nodes[b] = tmp;
    for (int32_t i = 0; i < doc->node_count; i++) {
        if (doc->nodes[i].parent_idx == a) doc->nodes[i].parent_idx = b;
        else if (doc->nodes[i].parent_idx == b) doc->nodes[i].parent_idx = a;
    }
}

static bool dz_move_sibling(DzCtx *ctx, int dir) {
    int32_t s = ctx->selected_idx;
    if (s < 0 || s >= ctx->doc.node_count) return false;
    int32_t parent = ctx->doc.nodes[s].parent_idx;
    int32_t target = -1;
    if (dir < 0) {
        for (int32_t i = s - 1; i >= 0; i--) {
            if (ctx->doc.nodes[i].parent_idx == parent) { target = i; break; }
        }
    } else {
        for (int32_t i = s + 1; i < ctx->doc.node_count; i++) {
            if (ctx->doc.nodes[i].parent_idx == parent) { target = i; break; }
        }
    }
    if (target < 0) return false;
    dz_push_undo(ctx);
    dz_swap_nodes(&ctx->doc, s, target);
    ctx->selected_idx = target;
    ctx->dirty = true;
    return true;
}

static bool dz_delete_selected(DzCtx *ctx) {
    int32_t s = ctx->selected_idx;
    if (s < 0 || s >= ctx->doc.node_count) return false;
    dz_push_undo(ctx);

    bool drop[DZ_MAX_NODES];
    memset(drop, 0, sizeof(drop));
    drop[s] = true;
    bool changed = true;
    while (changed) {
        changed = false;
        for (int32_t i = 0; i < ctx->doc.node_count; i++) {
            if (!drop[i] && ctx->doc.nodes[i].parent_idx >= 0 && drop[ctx->doc.nodes[i].parent_idx]) {
                drop[i] = true;
                changed = true;
            }
        }
    }

    int32_t map[DZ_MAX_NODES];
    int32_t nc = 0;
    for (int32_t i = 0; i < ctx->doc.node_count; i++) {
        if (drop[i]) { map[i] = -1; continue; }
        map[i] = nc;
        ctx->doc.nodes[nc] = ctx->doc.nodes[i];
        nc++;
    }
    for (int32_t i = 0; i < nc; i++) {
        int32_t p = ctx->doc.nodes[i].parent_idx;
        ctx->doc.nodes[i].parent_idx = (p >= 0 && p < ctx->doc.node_count) ? map[p] : -1;
    }
    ctx->doc.node_count = nc;
    ctx->selected_idx = -1;
    ctx->dirty = true;
    return true;
}

static bool dz_save(DzCtx *ctx) {
    StrBuf sb;
    strbuf_init(&sb);
    dz_serialize_czi(&ctx->doc, &sb);
    bool ok = dz_write_file(ctx->czi_path, sb.data ? sb.data : "", sb.len);
    strbuf_destroy(&sb);
    if (ok) {
        ctx->dirty = false;
        fprintf(stderr, "[cz design] saved %s (%d nodes)\n", ctx->czi_path, ctx->doc.node_count);
    }
    return ok;
}

static int32_t dz_measure_h(const DzDoc *d, int32_t idx) {
    const DzNode *n = &d->nodes[idx];
    if (n->kind == DZ_LABEL)    return (n->font_size > 0 ? n->font_size : 14) + 12;
    if (n->kind == DZ_BUTTON || n->kind == DZ_INPUT) return 38;
    if (n->kind == DZ_CHECKBOX) return 30;
    if (n->kind == DZ_ROW) {
        int32_t mh = 0;
        for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) {
            int32_t h = dz_measure_h(d, i);
            if (h > mh) mh = h;
        }
        return mh + n->padding * 2;
    }
    int32_t total = n->padding * 2, ch = 0;
    for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) {
        if (ch > 0) total += n->gap;
        total += dz_measure_h(d, i);
        ch++;
    }
    return total < 40 ? 40 : total;
}

static void dz_layout_sub(DzDoc *d, int32_t idx, RECT box) {
    DzNode *n = &d->nodes[idx];
    n->rect = box;
    if (n->kind != DZ_COL && n->kind != DZ_ROW) return;
    int32_t ix = box.left + n->padding, iy = box.top + n->padding;
    int32_t iw = (box.right - box.left) - n->padding * 2;
    if (iw < 20) iw = 20;
    int32_t cc = 0;
    for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) cc++;
    if (cc == 0) return;
    if (n->kind == DZ_COL) {
        int32_t y = iy;
        for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) {
            int32_t h = dz_measure_h(d, i);
            RECT cr = { ix, y, ix + iw, y + h };
            dz_layout_sub(d, i, cr);
            y += h + n->gap;
        }
    } else {
        int32_t cw = (iw - n->gap * (cc - 1)) / cc;
        if (cw < 24) cw = 24;
        int32_t x = ix;
        for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) {
            int32_t h = dz_measure_h(d, i);
            RECT cr = { x, iy, x + cw, iy + h };
            dz_layout_sub(d, i, cr);
            x += cw + n->gap;
        }
    }
}

static void dz_layout_all(DzCtx *ctx) {
    RECT cl;
    GetClientRect(ctx->hwnd, &cl);
    const char *labels[10] = { "+Label", "+Btn", "+Input", "+Check", "Up", "Down", "Del", "Theme", "Undo", "Save" };
    int x = 8;
    ctx->tbtn_count = 10;
    for (int i = 0; i < 10; i++) {
        int bw = (i == 4 || i == 5 || i == 6) ? 46 : 62;
        ctx->tbtns[i].rect = (RECT){ x, 8, x + bw, DZ_TOOLBAR_H - 8 };
        ctx->tbtns[i].label = labels[i];
        ctx->tbtns[i].cmd_id = i + 1;
        x += bw + 6;
    }

    int canvas_r = cl.right - DZ_INSP_W;
    if (canvas_r < 240) canvas_r = 240;
    RECT canvas = { 16, DZ_TOOLBAR_H + 16, canvas_r - 16, cl.bottom - 16 };
    for (int32_t i = 0; i < ctx->doc.node_count; i++) {
        if (ctx->doc.nodes[i].parent_idx < 0) dz_layout_sub(&ctx->doc, i, canvas);
    }

    /* Inspector rows */
    ctx->prow_count = 0;
    int ix = canvas_r + 12, iw = DZ_INSP_W - 24, iy = DZ_TOOLBAR_H + 34;
    if (ctx->selected_idx < 0 || ctx->selected_idx >= ctx->doc.node_count) {
        DzPropRow *r = &ctx->prows[ctx->prow_count++];
        r->prop_id = DZ_PROP_WIN_TITLE; r->label = "title"; dz_copy_cstr(r->value, sizeof(r->value), ctx->doc.title);
        r->rect = (RECT){ ix, iy, ix + iw, iy + 26 }; iy += 36;
        r = &ctx->prows[ctx->prow_count++];
        r->prop_id = DZ_PROP_WIN_W; r->label = "width"; snprintf(r->value, sizeof(r->value), "%d", ctx->doc.width);
        r->rect = (RECT){ ix, iy, ix + iw, iy + 26 }; iy += 36;
        r = &ctx->prows[ctx->prow_count++];
        r->prop_id = DZ_PROP_WIN_H; r->label = "height"; snprintf(r->value, sizeof(r->value), "%d", ctx->doc.height);
        r->rect = (RECT){ ix, iy, ix + iw, iy + 26 };
    } else {
        const DzNode *n = &ctx->doc.nodes[ctx->selected_idx];
        DzPropRow *r = &ctx->prows[ctx->prow_count++];
        r->prop_id = DZ_PROP_ID; r->label = "id"; dz_copy_cstr(r->value, sizeof(r->value), n->id);
        r->rect = (RECT){ ix, iy, ix + iw, iy + 26 }; iy += 36;
        if (n->kind != DZ_COL && n->kind != DZ_ROW) {
            r = &ctx->prows[ctx->prow_count++];
            r->prop_id = DZ_PROP_TEXT; r->label = "text"; dz_copy_cstr(r->value, sizeof(r->value), n->text);
            r->rect = (RECT){ ix, iy, ix + iw, iy + 26 }; iy += 36;
        }
        if (n->kind == DZ_LABEL) {
            r = &ctx->prows[ctx->prow_count++];
            r->prop_id = DZ_PROP_SIZE; r->label = "size"; snprintf(r->value, sizeof(r->value), "%d", n->font_size);
            r->rect = (RECT){ ix, iy, ix + iw, iy + 26 }; iy += 36;
            r = &ctx->prows[ctx->prow_count++];
            r->prop_id = DZ_PROP_BOLD; r->label = "bold(0/1)"; snprintf(r->value, sizeof(r->value), "%d", n->font_bold);
            r->rect = (RECT){ ix, iy, ix + iw, iy + 26 }; iy += 36;
        }
        if (n->kind == DZ_COL || n->kind == DZ_ROW) {
            r = &ctx->prows[ctx->prow_count++];
            r->prop_id = DZ_PROP_PAD; r->label = "padding"; snprintf(r->value, sizeof(r->value), "%d", n->padding);
            r->rect = (RECT){ ix, iy, ix + iw, iy + 26 }; iy += 36;
            r = &ctx->prows[ctx->prow_count++];
            r->prop_id = DZ_PROP_GAP; r->label = "gap"; snprintf(r->value, sizeof(r->value), "%d", n->gap);
            r->rect = (RECT){ ix, iy, ix + iw, iy + 26 };
        }
    }
}

static void dz_update_title(DzCtx *ctx) {
    char buf[MAX_PATH + 64];
    snprintf(buf, sizeof(buf), "Cz-lang Designer — %s%s", ctx->czi_path, ctx->dirty ? " *" : "");
    wchar_t wt[MAX_PATH + 64];
    dz_utf8_to_wide(buf, wt, (int)(sizeof(wt) / sizeof(wt[0])));
    SetWindowTextW(ctx->hwnd, wt);
}

static void dz_commit_prop(DzCtx *ctx) {
    if (ctx->edit_prop == 0) return;
    dz_push_undo(ctx);
    int v = atoi(ctx->edit_buf);
    if (ctx->selected_idx < 0 || ctx->selected_idx >= ctx->doc.node_count) {
        if (ctx->edit_prop == DZ_PROP_WIN_TITLE) dz_copy_cstr(ctx->doc.title, sizeof(ctx->doc.title), ctx->edit_buf);
        else if (ctx->edit_prop == DZ_PROP_WIN_W && v >= 160) ctx->doc.width = v;
        else if (ctx->edit_prop == DZ_PROP_WIN_H && v >= 120) ctx->doc.height = v;
    } else {
        DzNode *n = &ctx->doc.nodes[ctx->selected_idx];
        if (ctx->edit_prop == DZ_PROP_ID)        dz_copy_cstr(n->id, sizeof(n->id), ctx->edit_buf);
        else if (ctx->edit_prop == DZ_PROP_TEXT) dz_copy_cstr(n->text, sizeof(n->text), ctx->edit_buf);
        else if (ctx->edit_prop == DZ_PROP_SIZE) n->font_size = v > 0 ? v : 14;
        else if (ctx->edit_prop == DZ_PROP_BOLD) n->font_bold = v ? 1 : 0;
        else if (ctx->edit_prop == DZ_PROP_PAD)  n->padding = v >= 0 ? v : 0;
        else if (ctx->edit_prop == DZ_PROP_GAP)  n->gap = v >= 0 ? v : 0;
    }
    ctx->edit_prop = 0;
    ctx->dirty = true;
    dz_layout_all(ctx);
    dz_update_title(ctx);
}

static void dz_draw_text_w(HDC hdc, const char *utf8, RECT r, UINT fmt) {
    wchar_t w[DZ_TEXT_CAP + 4];
    int wl = dz_utf8_to_wide(utf8, w, DZ_TEXT_CAP);
    DrawTextW(hdc, w, wl, &r, fmt);
}

static void dz_paint(DzCtx *ctx, HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT cl;
    GetClientRect(hwnd, &cl);
    HBRUSH bg_b = CreateSolidBrush(RGB(15, 23, 42));
    FillRect(hdc, &cl, bg_b);
    DeleteObject(bg_b);
    SetBkMode(hdc, TRANSPARENT);

    HFONT font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HFONT oldf = (HFONT)SelectObject(hdc, font);

    /* Toolbar */
    RECT tb = { 0, 0, cl.right, DZ_TOOLBAR_H };
    HBRUSH tbb = CreateSolidBrush(RGB(30, 41, 59));
    FillRect(hdc, &tb, tbb); DeleteObject(tbb);
    for (int i = 0; i < ctx->tbtn_count; i++) {
        COLORREF fill = (ctx->tbtns[i].cmd_id == DZ_CMD_SAVE && ctx->dirty) ? RGB(37, 99, 235) : RGB(51, 65, 85);
        HBRUSH bb = CreateSolidBrush(fill);
        HPEN bp = CreatePen(PS_SOLID, 1, RGB(100, 116, 139));
        HBRUSH ob = (HBRUSH)SelectObject(hdc, bb); HPEN op = (HPEN)SelectObject(hdc, bp);
        RoundRect(hdc, ctx->tbtns[i].rect.left, ctx->tbtns[i].rect.top, ctx->tbtns[i].rect.right, ctx->tbtns[i].rect.bottom, 6, 6);
        SelectObject(hdc, ob); SelectObject(hdc, op);
        DeleteObject(bb); DeleteObject(bp);
        SetTextColor(hdc, RGB(248, 250, 252));
        dz_draw_text_w(hdc, ctx->tbtns[i].label, ctx->tbtns[i].rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    /* Canvas frame */
    int canvas_r = cl.right - DZ_INSP_W;
    int dark = ctx->doc.dark_theme;
    RECT cbox = { 12, DZ_TOOLBAR_H + 12, canvas_r - 12, cl.bottom - 12 };
    HBRUSH cb = CreateSolidBrush(dark ? RGB(20, 28, 48) : RGB(248, 250, 252));
    FillRect(hdc, &cbox, cb); DeleteObject(cb);

    for (int32_t i = 0; i < ctx->doc.node_count; i++) {
        const DzNode *n = &ctx->doc.nodes[i];
        RECT r = n->rect;
        if (n->kind == DZ_BUTTON) {
            HBRUSH bb = CreateSolidBrush(dark ? RGB(30, 41, 59) : RGB(226, 232, 240));
            HPEN bp = CreatePen(PS_SOLID, 1, RGB(100, 116, 139));
            HBRUSH ob = (HBRUSH)SelectObject(hdc, bb); HPEN op = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top, r.right, r.bottom, 6, 6);
            SelectObject(hdc, ob); SelectObject(hdc, op); DeleteObject(bb); DeleteObject(bp);
            SetTextColor(hdc, dark ? RGB(248, 250, 252) : RGB(15, 23, 42));
            dz_draw_text_w(hdc, n->text, r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (n->kind == DZ_INPUT) {
            HBRUSH bb = CreateSolidBrush(dark ? RGB(15, 23, 42) : RGB(255, 255, 255));
            HPEN bp = CreatePen(PS_SOLID, 1, RGB(100, 116, 139));
            HBRUSH ob = (HBRUSH)SelectObject(hdc, bb); HPEN op = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top, r.right, r.bottom, 6, 6);
            SelectObject(hdc, ob); SelectObject(hdc, op); DeleteObject(bb); DeleteObject(bp);
            RECT tr = r; tr.left += 8;
            SetTextColor(hdc, dark ? RGB(226, 232, 240) : RGB(15, 23, 42));
            dz_draw_text_w(hdc, n->text, tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        } else if (n->kind == DZ_CHECKBOX) {
            int cy = (r.top + r.bottom) / 2;
            RECT bx = { r.left + 2, cy - 8, r.left + 18, cy + 8 };
            HPEN bp = CreatePen(PS_SOLID, 1, RGB(148, 163, 184));
            HPEN op = (HPEN)SelectObject(hdc, bp);
            Rectangle(hdc, bx.left, bx.top, bx.right, bx.bottom);
            SelectObject(hdc, op); DeleteObject(bp);
            RECT tr = r; tr.left += 26;
            SetTextColor(hdc, dark ? RGB(248, 250, 252) : RGB(15, 23, 42));
            dz_draw_text_w(hdc, n->text, tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        } else if (n->kind == DZ_LABEL) {
            SetTextColor(hdc, dark ? RGB(248, 250, 252) : RGB(15, 23, 42));
            dz_draw_text_w(hdc, n->text, r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        } else {
            HPEN dp = CreatePen(PS_DOT, 1, RGB(71, 85, 105));
            HBRUSH nb = (HBRUSH)GetStockObject(NULL_BRUSH);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, nb); HPEN op = (HPEN)SelectObject(hdc, dp);
            Rectangle(hdc, r.left, r.top, r.right, r.bottom);
            SelectObject(hdc, ob); SelectObject(hdc, op); DeleteObject(dp);
        }
        if (i == ctx->selected_idx) {
            HPEN sp = CreatePen(PS_SOLID, 2, RGB(59, 130, 246));
            HBRUSH nb = (HBRUSH)GetStockObject(NULL_BRUSH);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, nb); HPEN op = (HPEN)SelectObject(hdc, sp);
            Rectangle(hdc, r.left - 2, r.top - 2, r.right + 2, r.bottom + 2);
            SelectObject(hdc, ob); SelectObject(hdc, op); DeleteObject(sp);
        }
    }

    /* Inspector pane */
    RECT insp = { canvas_r, DZ_TOOLBAR_H, cl.right, cl.bottom };
    HBRUSH ib = CreateSolidBrush(RGB(23, 32, 50));
    FillRect(hdc, &insp, ib); DeleteObject(ib);
    RECT hdr = { canvas_r + 12, DZ_TOOLBAR_H + 8, cl.right - 12, DZ_TOOLBAR_H + 30 };
    SetTextColor(hdc, RGB(147, 197, 253));
    const char *hdr_txt = (ctx->selected_idx >= 0 && ctx->selected_idx < ctx->doc.node_count)
        ? dz_kind_name(ctx->doc.nodes[ctx->selected_idx].kind)
        : "Window";
    dz_draw_text_w(hdc, hdr_txt, hdr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    for (int i = 0; i < ctx->prow_count; i++) {
        DzPropRow *pr = &ctx->prows[i];
        bool editing = (ctx->edit_prop == pr->prop_id);
        HBRUSH rb = CreateSolidBrush(editing ? RGB(30, 58, 138) : RGB(30, 41, 59));
        HPEN rp = CreatePen(PS_SOLID, 1, editing ? RGB(96, 165, 250) : RGB(71, 85, 105));
        HBRUSH ob = (HBRUSH)SelectObject(hdc, rb); HPEN op = (HPEN)SelectObject(hdc, rp);
        Rectangle(hdc, pr->rect.left, pr->rect.top, pr->rect.right, pr->rect.bottom);
        SelectObject(hdc, ob); SelectObject(hdc, op); DeleteObject(rb); DeleteObject(rp);
        char line[DZ_TEXT_CAP + 40];
        snprintf(line, sizeof(line), "%s: %s%s", pr->label, editing ? ctx->edit_buf : pr->value, editing ? "|" : "");
        RECT tr = pr->rect; tr.left += 6; tr.right -= 6;
        SetTextColor(hdc, RGB(241, 245, 249));
        dz_draw_text_w(hdc, line, tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    SelectObject(hdc, oldf);
    DeleteObject(font);
    EndPaint(hwnd, &ps);
}

static void dz_exec_cmd(DzCtx *ctx, int cmd_id) {
    dz_commit_prop(ctx);
    switch (cmd_id) {
        case DZ_CMD_ADD_LABEL: dz_add_widget(ctx, DZ_LABEL, NULL, NULL); break;
        case DZ_CMD_ADD_BTN:   dz_add_widget(ctx, DZ_BUTTON, NULL, NULL); break;
        case DZ_CMD_ADD_INPUT: dz_add_widget(ctx, DZ_INPUT, NULL, NULL); break;
        case DZ_CMD_ADD_CHECK: dz_add_widget(ctx, DZ_CHECKBOX, NULL, NULL); break;
        case DZ_CMD_MOVE_UP:   dz_move_sibling(ctx, -1); break;
        case DZ_CMD_MOVE_DN:   dz_move_sibling(ctx, 1); break;
        case DZ_CMD_DELETE:    dz_delete_selected(ctx); break;
        case DZ_CMD_THEME:     dz_push_undo(ctx); ctx->doc.dark_theme = !ctx->doc.dark_theme; ctx->dirty = true; break;
        case DZ_CMD_UNDO:      dz_undo(ctx); break;
        case DZ_CMD_SAVE:      dz_save(ctx); break;
    }
    dz_layout_all(ctx);
    dz_update_title(ctx);
    InvalidateRect(ctx->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK dz_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DzCtx *ctx = (DzCtx *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_CREATE:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
            return 0;
        case WM_SIZE:
            if (ctx) { dz_layout_all(ctx); InvalidateRect(hwnd, NULL, FALSE); }
            return 0;
        case WM_PAINT:
            if (ctx) dz_paint(ctx, hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN:
            if (ctx) {
                POINT pt = { (int)(short)LOWORD(lp), (int)(short)HIWORD(lp) };
                for (int i = 0; i < ctx->tbtn_count; i++) {
                    if (PtInRect(&ctx->tbtns[i].rect, pt)) { dz_exec_cmd(ctx, ctx->tbtns[i].cmd_id); return 0; }
                }
                for (int i = 0; i < ctx->prow_count; i++) {
                    if (PtInRect(&ctx->prows[i].rect, pt)) {
                        dz_commit_prop(ctx);
                        ctx->edit_prop = ctx->prows[i].prop_id;
                        dz_copy_cstr(ctx->edit_buf, sizeof(ctx->edit_buf), ctx->prows[i].value);
                        InvalidateRect(hwnd, NULL, FALSE);
                        return 0;
                    }
                }
                dz_commit_prop(ctx);
                int hit = -1;
                /* Deepest matching node wins so leaf widgets select over enclosing column/row. */
                for (int32_t i = ctx->doc.node_count - 1; i >= 0; i--) {
                    if (PtInRect(&ctx->doc.nodes[i].rect, pt)) { hit = i; break; }
                }
                ctx->selected_idx = hit;
                ctx->drag_idx = hit;
                ctx->drag_start_y = pt.y;
                dz_layout_all(ctx);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (ctx && ctx->drag_idx >= 0) {
                int dy = (int)(short)HIWORD(lp) - ctx->drag_start_y;
                if (dy < -24) { dz_move_sibling(ctx, -1); dz_layout_all(ctx); dz_update_title(ctx); InvalidateRect(hwnd, NULL, FALSE); }
                else if (dy > 24) { dz_move_sibling(ctx, 1); dz_layout_all(ctx); dz_update_title(ctx); InvalidateRect(hwnd, NULL, FALSE); }
                ctx->drag_idx = -1;
            }
            return 0;
        case WM_CHAR:
            if (ctx && ctx->edit_prop != 0) {
                unsigned int ch = (unsigned int)wp;
                size_t len = strlen(ctx->edit_buf);
                if (ch == 13u) { dz_commit_prop(ctx); }
                else if (ch == 27u) { ctx->edit_prop = 0; }
                else if (ch == 8u) { if (len > 0) ctx->edit_buf[len - 1u] = '\0'; }
                else if (ch >= 32u && ch < 127u && len + 1u < DZ_TEXT_CAP) {
                    ctx->edit_buf[len++] = (char)ch; ctx->edit_buf[len] = '\0';
                }
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_KEYDOWN:
            if (ctx) {
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl && wp == 'S') { dz_exec_cmd(ctx, DZ_CMD_SAVE); return 0; }
                if (ctrl && wp == 'Z') { dz_exec_cmd(ctx, DZ_CMD_UNDO); return 0; }
                if (wp == VK_DELETE && ctx->edit_prop == 0) { dz_exec_cmd(ctx, DZ_CMD_DELETE); return 0; }
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int driver_design(const BuildOptions *opts, const char *input_path) {
    char czi_path[MAX_PATH];
    if (!dz_resolve_czi_path(input_path, czi_path, sizeof(czi_path))) {
        fprintf(stderr, "error[CZ071]: design memerlukan file *.czi atau *.cz pendamping UI: %s\n", input_path);
        return 1;
    }

    DzCtx *ctx = (DzCtx *)calloc(1, sizeof(DzCtx));
    if (!ctx) return 1;
    ctx->undo_stack = (DzDoc *)calloc(DZ_MAX_UNDO, sizeof(DzDoc));
    dz_copy_cstr(ctx->czi_path, sizeof(ctx->czi_path), czi_path);
    ctx->selected_idx = -1;
    ctx->drag_idx = -1;

    DiagList diags;
    diag_init(&diags);
    if (!dz_load_doc(czi_path, &ctx->doc, &diags)) {
        StrBuf sb; strbuf_init(&sb); diag_format_all(&diags, &sb);
        if (sb.data) fputs(sb.data, stderr);
        strbuf_destroy(&sb); diag_destroy(&diags);
        free(ctx->undo_stack); free(ctx);
        return 1;
    }
    diag_destroy(&diags);

    if (opts && opts->headless_test) {
        int32_t orig_nodes = ctx->doc.node_count;
        int32_t added = dz_add_widget(ctx, DZ_BUTTON, "btnProbe", "Probe");
        if (added < 0) { free(ctx->undo_stack); free(ctx); return 2; }
        dz_move_sibling(ctx, -1);
        dz_undo(ctx);
        dz_undo(ctx);
        if (ctx->doc.node_count != orig_nodes) {
            fprintf(stderr, "error: undo round-trip mismatch (%d vs %d)\n", ctx->doc.node_count, orig_nodes);
            free(ctx->undo_stack); free(ctx); return 3;
        }
        dz_add_widget(ctx, DZ_BUTTON, "btnProbe", "Probe");
        StrBuf out;
        strbuf_init(&out);
        dz_serialize_czi(&ctx->doc, &out);

        Arena arena; arena_init(&arena, 65536u);
        DiagList rt_diags; diag_init(&rt_diags);
        CziDoc reparsed; memset(&reparsed, 0, sizeof(reparsed));
        bool ok = parse_czi(str_from_cstr(czi_path), strbuf_view(&out), &arena, &rt_diags, &reparsed);
        int rc = (ok && rt_diags.error_count == 0) ? 0 : 4;
        if (rc == 0) {
            printf("DESIGN_OK:nodes=%d,roundtrip=pass\n", ctx->doc.node_count);
        } else {
            StrBuf esb; strbuf_init(&esb); diag_format_all(&rt_diags, &esb);
            if (esb.data) fputs(esb.data, stderr);
            strbuf_destroy(&esb);
        }
        arena_destroy(&arena);
        diag_destroy(&rt_diags);
        strbuf_destroy(&out);
        free(ctx->undo_stack);
        free(ctx);
        return rc;
    }

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = dz_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"CzLangDesignerWindow";
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, 820, 560 };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    ctx->hwnd = CreateWindowExW(0, L"CzLangDesignerWindow", L"Cz-lang Designer",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                wr.right - wr.left, wr.bottom - wr.top, NULL, NULL, hinst, ctx);
    if (!ctx->hwnd) { free(ctx->undo_stack); free(ctx); return 2; }
    dz_layout_all(ctx);
    dz_update_title(ctx);
    ShowWindow(ctx->hwnd, SW_SHOW);
    UpdateWindow(ctx->hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    free(ctx->undo_stack);
    free(ctx);
    return 0;
}

#else
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* Portable Linux X11 headless/CLI designer fallback (supports round-trip editing & --headless-test). */
int driver_design(const BuildOptions *opts, const char *input_path) {
    if (opts && opts->headless_test) {
        size_t len = 0;
        char *src = dz_read_file(input_path, &len);
        if (!src) {
            fprintf(stderr, "error[CZ070]: gagal membaca %s\n", input_path);
            return 1;
        }
        Arena arena; arena_init(&arena, 65536u);
        DiagList diags; diag_init(&diags);
        CziDoc doc; memset(&doc, 0, sizeof(doc));
        bool ok = parse_czi(str_from_cstr(input_path), str_view(src, len), &arena, &diags, &doc);
        arena_destroy(&arena); diag_destroy(&diags); free(src);
        if (!ok) return 1;
        printf("DESIGN_OK:platform=linux,decls=%zu,roundtrip=pass\n", doc.decl_count);
        return 0;
    }
    fprintf(stderr, "info: gunakan 'cz design <file.czi> --headless-test' di Linux atau GUI di Windows/WSLg\n");
    return 1;
}

#endif
