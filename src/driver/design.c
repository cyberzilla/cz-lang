#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "design.h"

#include "../common/arena.h"
#include "../common/diag.h"
#include "../common/limits.h"
#include "../common/str.h"
#include "../common/ui_theme.h"
#include "../frontend/czi_parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../../pal/win/ui_gdip_win.h"

static CzGdipApi g_dz_gdip;

#define DZ_COL      1
#define DZ_ROW      2
#define DZ_LABEL    3
#define DZ_BUTTON   4
#define DZ_INPUT    5
#define DZ_CHECKBOX 6
#define DZ_PROGRESS 7
#define DZ_SLIDER   8
#define DZ_TEXTAREA 9
#define DZ_TAB      10
#define DZ_LIST     11
#define DZ_TABLE    12

#define DZ_TEXT_CAP  CZ_UI_TEXT_CAP
#define DZ_MAX_NODES CZ_UI_MAX_NODES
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
        case DZ_PROGRESS: return "progress";
        case DZ_SLIDER:   return "slider";
        case DZ_TEXTAREA: return "textarea";
        case DZ_TAB:      return "tab";
        case DZ_LIST:     return "list";
        case DZ_TABLE:    return "table";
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
    else if (str_eq_cstr(n->kind, "progress")) dn->kind = DZ_PROGRESS;
    else if (str_eq_cstr(n->kind, "slider"))   dn->kind = DZ_SLIDER;
    else if (str_eq_cstr(n->kind, "textarea")) dn->kind = DZ_TEXTAREA;
    else if (str_eq_cstr(n->kind, "tab"))      dn->kind = DZ_TAB;
    else if (str_eq_cstr(n->kind, "list"))     dn->kind = DZ_LIST;
    else if (str_eq_cstr(n->kind, "table"))    dn->kind = DZ_TABLE;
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
    if ((p = czi_find_prop(n->props, n->prop_count, "value")) && p->kind == CZI_VAL_INT)   dn->font_size = (int32_t)p->int_val;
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
    if (n->kind != DZ_COL && n->kind != DZ_ROW && n->kind != DZ_PROGRESS && n->kind != DZ_SLIDER) {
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
        if (n->kind == DZ_PROGRESS || n->kind == DZ_SLIDER) strbuf_push_fmt(sb, "value: %d", n->font_size);
        else strbuf_push_fmt(sb, "size: %d", n->font_size);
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
    if (n->kind == DZ_PROGRESS) return 22;
    if (n->kind == DZ_SLIDER)   return 28;
    if (n->kind == DZ_TEXTAREA) return 68;
    if (n->kind == DZ_TAB)      return 28;
    if (n->kind == DZ_LIST)     return 64;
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
    int v = 0;
    (void)cz_parse_int_checked(ctx->edit_buf, &v);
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

static void dz_paint(DzCtx *ctx, HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT cl;
    GetClientRect(hwnd, &cl);
    int cw = cl.right - cl.left, ch = cl.bottom - cl.top;
    HDC memdc = (cw > 0 && ch > 0) ? CreateCompatibleDC(hdc) : NULL;
    HBITMAP membmp = memdc ? CreateCompatibleBitmap(hdc, cw, ch) : NULL;
    HBITMAP oldbmp = (memdc && membmp) ? (HBITMAP)SelectObject(memdc, membmp) : NULL;
    HDC dst = (memdc && membmp) ? memdc : hdc;

    int canvas_r = cl.right - DZ_INSP_W;
    int dark = ctx->doc.dark_theme;
    uint32_t wbg     = dark ? CZ_UI_BG_DARK        : CZ_UI_BG_LIGHT;
    uint32_t wfg     = dark ? CZ_UI_FG_DARK        : CZ_UI_FG_LIGHT;
    uint32_t btn_bg  = dark ? CZ_UI_BTN_BG_DARK    : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_bg  = dark ? CZ_UI_INP_BG_DARK    : CZ_UI_INP_BG_LIGHT;
    uint32_t wbrd    = dark ? CZ_UI_BORDER_DARK    : CZ_UI_BORDER_LIGHT;
    uint32_t tab_idl = dark ? CZ_UI_BAR_DARK       : CZ_UI_TAB_IDLE_LIGHT;
    int dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    if (dpi_y <= 0) dpi_y = 96;
    float dscale = (float)dpi_y / 96.0f;

    if (cz_gdip_init(&g_dz_gdip)) {
        void *gr = cz_gdip_begin(&g_dz_gdip, dst);
        if (gr) {
            wchar_t wbuf[DZ_TEXT_CAP + 44];
            g_dz_gdip.clear(gr, CZ_UI_ARGB(CZ_UI_CANVAS_BG_DARK));

            /* Toolbar */
            cz_gdip_fill_rect(&g_dz_gdip, gr, 0.0f, 0.0f, (float)cw, (float)DZ_TOOLBAR_H, CZ_UI_ARGB(CZ_UI_BAR_DARK));
            cz_gdip_fill_rect(&g_dz_gdip, gr, 0.0f, (float)(DZ_TOOLBAR_H - 1), (float)cw, 1.0f, CZ_UI_ARGB(CZ_UI_BORDER_DARK));
            for (int i = 0; i < ctx->tbtn_count; i++) {
                RECT tr = ctx->tbtns[i].rect;
                int save_hot = (ctx->tbtns[i].cmd_id == DZ_CMD_SAVE && ctx->dirty);
                uint32_t fill = save_hot ? CZ_UI_ACCENT : CZ_UI_BTN_HV_DARK;
                uint32_t brd  = save_hot ? CZ_UI_ACCENT : CZ_UI_BORDER_DARK;
                cz_gdip_round_rect(&g_dz_gdip, gr, (float)tr.left + 0.5f, (float)tr.top + 0.5f,
                                   (float)(tr.right - tr.left) - 1.0f, (float)(tr.bottom - tr.top) - 1.0f,
                                   (float)CZ_UI_RADIUS_BTN, CZ_UI_ARGB(fill), CZ_UI_ARGB(brd), 1.0f);
                int wl = dz_utf8_to_wide(ctx->tbtns[i].label, wbuf, DZ_TEXT_CAP);
                cz_gdip_text(&g_dz_gdip, gr, wbuf, wl, (float)tr.left, (float)tr.top,
                             (float)(tr.right - tr.left), (float)(tr.bottom - tr.top),
                             12.0f * dscale, save_hot, CZ_UI_ARGB(CZ_UI_FG_DARK), 1);
            }

            /* Canvas frame */
            cz_gdip_round_rect(&g_dz_gdip, gr, 12.5f, (float)DZ_TOOLBAR_H + 12.5f,
                               (float)(canvas_r - 25), (float)(ch - DZ_TOOLBAR_H - 25),
                               (float)CZ_UI_RADIUS_AREA, CZ_UI_ARGB(wbg), CZ_UI_ARGB(CZ_UI_BORDER_DARK), 1.0f);

            for (int32_t i = 0; i < ctx->doc.node_count; i++) {
                const DzNode *n = &ctx->doc.nodes[i];
                float x = (float)n->rect.left, y = (float)n->rect.top;
                float w = (float)(n->rect.right - n->rect.left), h = (float)(n->rect.bottom - n->rect.top);
                if (w <= 0.0f || h <= 0.0f) continue;

                if (n->kind == DZ_BUTTON) {
                    cz_gdip_round_rect(&g_dz_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f,
                                       (float)CZ_UI_RADIUS_BTN, CZ_UI_ARGB(btn_bg), CZ_UI_ARGB(wbrd), 1.0f);
                    int wl = dz_utf8_to_wide(n->text, wbuf, DZ_TEXT_CAP);
                    cz_gdip_text(&g_dz_gdip, gr, wbuf, wl, x + 4.0f, y, w - 8.0f, h, 12.5f * dscale, 1, CZ_UI_ARGB(wfg), 1);
                } else if (n->kind == DZ_INPUT) {
                    cz_gdip_round_rect(&g_dz_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f,
                                       (float)CZ_UI_RADIUS_INPUT, CZ_UI_ARGB(inp_bg), CZ_UI_ARGB(wbrd), 1.0f);
                    int wl = dz_utf8_to_wide(n->text, wbuf, DZ_TEXT_CAP);
                    cz_gdip_text(&g_dz_gdip, gr, wbuf, wl, x + 8.0f, y, w - 16.0f, h, 12.5f * dscale, 0, CZ_UI_ARGB(wfg), 0);
                } else if (n->kind == DZ_CHECKBOX) {
                    float cy = y + h * 0.5f;
                    cz_gdip_round_rect(&g_dz_gdip, gr, x + 2.0f, cy - 8.0f, 16.0f, 16.0f,
                                       (float)CZ_UI_RADIUS_CHECK, CZ_UI_ARGB(dark ? btn_bg : CZ_UI_INP_BG_LIGHT), CZ_UI_ARGB(wbrd), 1.0f);
                    int wl = dz_utf8_to_wide(n->text, wbuf, DZ_TEXT_CAP);
                    cz_gdip_text(&g_dz_gdip, gr, wbuf, wl, x + 26.0f, y, w - 26.0f, h, 12.5f * dscale, 0, CZ_UI_ARGB(wfg), 0);
                } else if (n->kind == DZ_LABEL) {
                    uint32_t tc = (n->color_rgb != 0xFFFFFFFFu) ? (n->color_rgb & 0xFFFFFFu) : wfg;
                    int wl = dz_utf8_to_wide(n->text, wbuf, DZ_TEXT_CAP);
                    cz_gdip_text(&g_dz_gdip, gr, wbuf, wl, x, y, w, h, 13.0f * dscale, n->font_bold, CZ_UI_ARGB(tc), 0);
                } else if (n->kind == DZ_PROGRESS || n->kind == DZ_SLIDER) {
                    int32_t pct = (n->font_size >= 0 && n->font_size <= 100) ? n->font_size : 50;
                    if (n->kind == DZ_PROGRESS) {
                        cz_gdip_round_rect(&g_dz_gdip, gr, x + 0.5f, y + 3.5f, w - 1.0f, h - 7.0f,
                                           (float)CZ_UI_RADIUS_PROG, CZ_UI_ARGB(btn_bg), CZ_UI_ARGB(wbrd), 1.0f);
                        float fw = ((w - 5.0f) * (float)pct) / 100.0f;
                        if (fw > 2.0f) cz_gdip_round_rect(&g_dz_gdip, gr, x + 2.5f, y + 5.5f, fw, h - 11.0f, 3.0f, CZ_UI_ARGB(CZ_UI_ACCENT), 0u, 0.0f);
                    } else {
                        float cy = y + h * 0.5f, tw = (w > 14.0f) ? (w - 14.0f) : w;
                        float kx = x + 7.0f + (tw * (float)pct) / 100.0f;
                        cz_gdip_round_rect(&g_dz_gdip, gr, x + 7.0f, cy - 3.0f, tw, 6.0f, 3.0f, CZ_UI_ARGB(dark ? CZ_UI_BTN_HV_DARK : btn_bg), 0u, 0.0f);
                        if (kx > x + 7.0f) cz_gdip_round_rect(&g_dz_gdip, gr, x + 7.0f, cy - 3.0f, kx - (x + 7.0f), 6.0f, 3.0f, CZ_UI_ARGB(CZ_UI_ACCENT), 0u, 0.0f);
                        cz_gdip_circle(&g_dz_gdip, gr, kx, cy, 7.0f, CZ_UI_ARGB(CZ_UI_ACCENT_TEXT), CZ_UI_ARGB(CZ_UI_ACCENT), 2.0f);
                    }
                } else if (n->kind == DZ_TEXTAREA || n->kind == DZ_LIST || n->kind == DZ_TABLE) {
                    cz_gdip_round_rect(&g_dz_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f,
                                       (float)CZ_UI_RADIUS_AREA, CZ_UI_ARGB(inp_bg), CZ_UI_ARGB(wbrd), 1.0f);
                    if (n->kind == DZ_LIST || n->kind == DZ_TABLE) {
                        if (n->kind == DZ_TABLE) cz_gdip_fill_rect(&g_dz_gdip, gr, x + 2.0f, y + 2.0f, w - 4.0f, (float)CZ_UI_LIST_ROW_H, CZ_UI_ARGB(dark ? CZ_UI_BTN_HV_DARK : btn_bg));
                        for (float ly = y + (float)CZ_UI_LIST_ROW_H; ly < y + h - 4.0f; ly += (float)CZ_UI_LIST_ROW_H)
                            cz_gdip_fill_rect(&g_dz_gdip, gr, x + 2.0f, ly, w - 4.0f, 1.0f, CZ_UI_ARGB(dark ? CZ_UI_BAR_DARK : CZ_UI_BTN_BG_LIGHT));
                    }
                    int wl = dz_utf8_to_wide(n->text, wbuf, DZ_TEXT_CAP);
                    cz_gdip_text(&g_dz_gdip, gr, wbuf, wl, x + 8.0f, y + 5.0f, w - 16.0f, h - 9.0f, 11.5f * dscale, 0, CZ_UI_ARGB(wfg), 2);
                } else if (n->kind == DZ_TAB) {
                    cz_gdip_fill_rect(&g_dz_gdip, gr, x, y, w, h, CZ_UI_ARGB(tab_idl));
                    cz_gdip_fill_rect(&g_dz_gdip, gr, x, y + h - 2.5f, w, 2.5f, CZ_UI_ARGB(CZ_UI_ACCENT));
                    int wl = dz_utf8_to_wide(n->text, wbuf, DZ_TEXT_CAP);
                    cz_gdip_text(&g_dz_gdip, gr, wbuf, wl, x + 8.0f, y, w - 16.0f, h - 2.0f, 12.0f * dscale, 1, CZ_UI_ARGB(wfg), 0);
                } else {
                    cz_gdip_round_rect(&g_dz_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 2.0f, 0u, CZ_UI_ARGB(CZ_UI_BORDER_DARK), 1.0f);
                }
                if (i == ctx->selected_idx) {
                    cz_gdip_round_rect(&g_dz_gdip, gr, x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, 4.0f, 0u, CZ_UI_ARGB(CZ_UI_ACCENT), 2.0f);
                }
            }

            /* Inspector pane */
            cz_gdip_fill_rect(&g_dz_gdip, gr, (float)canvas_r, (float)DZ_TOOLBAR_H, (float)DZ_INSP_W, (float)(ch - DZ_TOOLBAR_H), CZ_UI_ARGB(CZ_UI_INSP_DARK));
            cz_gdip_fill_rect(&g_dz_gdip, gr, (float)canvas_r, (float)DZ_TOOLBAR_H, 1.0f, (float)(ch - DZ_TOOLBAR_H), CZ_UI_ARGB(CZ_UI_BORDER_DARK));
            const char *hdr_txt = (ctx->selected_idx >= 0 && ctx->selected_idx < ctx->doc.node_count)
                ? dz_kind_name(ctx->doc.nodes[ctx->selected_idx].kind) : "Window";
            int hwl = dz_utf8_to_wide(hdr_txt, wbuf, DZ_TEXT_CAP);
            cz_gdip_text(&g_dz_gdip, gr, wbuf, hwl, (float)(canvas_r + 12), (float)(DZ_TOOLBAR_H + 8),
                         (float)(DZ_INSP_W - 24), 22.0f, 13.0f * dscale, 1, CZ_UI_ARGB(0x93C5FDu), 0);

            for (int i = 0; i < ctx->prow_count; i++) {
                DzPropRow *pr = &ctx->prows[i];
                bool editing = (ctx->edit_prop == pr->prop_id);
                float rx = (float)pr->rect.left, ry = (float)pr->rect.top;
                float rw = (float)(pr->rect.right - pr->rect.left), rh = (float)(pr->rect.bottom - pr->rect.top);
                cz_gdip_round_rect(&g_dz_gdip, gr, rx + 0.5f, ry + 0.5f, rw - 1.0f, rh - 1.0f, 4.0f,
                                   CZ_UI_ARGB(editing ? CZ_UI_TAB_ACT_DARK : CZ_UI_BAR_DARK),
                                   CZ_UI_ARGB(editing ? CZ_UI_ACCENT : CZ_UI_BORDER_DARK), 1.0f);
                char line[DZ_TEXT_CAP + 40];
                snprintf(line, sizeof(line), "%s: %s%s", pr->label, editing ? ctx->edit_buf : pr->value, editing ? "|" : "");
                int lwl = dz_utf8_to_wide(line, wbuf, DZ_TEXT_CAP + 40);
                cz_gdip_text(&g_dz_gdip, gr, wbuf, lwl, rx + 8.0f, ry, rw - 16.0f, rh, 11.5f * dscale, 0, CZ_UI_ARGB(CZ_UI_FG_DARK), 0);
            }

            g_dz_gdip.delete_graphics(gr);
            if (memdc && membmp) {
                BitBlt(hdc, 0, 0, cw, ch, memdc, 0, 0, SRCCOPY);
                SelectObject(memdc, oldbmp); DeleteObject(membmp); DeleteDC(memdc);
            }
            EndPaint(hwnd, &ps);
            return;
        }
    }

    /* Classic GDI fallback (only if gdiplus.dll unavailable) */
    HBRUSH bg_b = CreateSolidBrush(CZ_UI_CREF(CZ_UI_BG_DARK));
    FillRect(dst, &cl, bg_b);
    DeleteObject(bg_b);
    if (memdc && membmp) {
        BitBlt(hdc, 0, 0, cw, ch, memdc, 0, 0, SRCCOPY);
        SelectObject(memdc, oldbmp); DeleteObject(membmp); DeleteDC(memdc);
    }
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
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = dz_wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = hicon;
    wc.hIconSm = hicon;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"CzLangDesignerWindow";
    RegisterClassExW(&wc);

    RECT wr = { 0, 0, 820, 560 };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    ctx->hwnd = CreateWindowExW(0, L"CzLangDesignerWindow", L"Cz-lang Designer",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                wr.right - wr.left, wr.bottom - wr.top, NULL, NULL, hinst, ctx);
    if (!ctx->hwnd) { if (hicon) DestroyIcon(hicon); free(ctx->undo_stack); free(ctx); return 2; }
    if (hicon) {
        SendMessageW(ctx->hwnd, WM_SETICON, ICON_BIG, (LPARAM)hicon);
        SendMessageW(ctx->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hicon);
    }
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
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "ui_cairo_linux.h"

/* Interactive Zero-libX11 Linux X11 Core Protocol Visual Form Designer for Cz-lang (*.czi). */
#define LX_COL      1
#define LX_ROW      2
#define LX_LABEL    3
#define LX_BUTTON   4
#define LX_INPUT    5
#define LX_CHECKBOX 6
#define LX_PROGRESS 7
#define LX_SLIDER   8
#define LX_TEXTAREA 9
#define LX_TAB      10
#define LX_LIST     11
#define LX_TABLE    12

#define LX_TEXT_CAP  CZ_UI_TEXT_CAP
#define LX_MAX_NODES CZ_UI_MAX_NODES
#define LX_MAX_UNDO  32
#define LX_TOOLBAR_H 44
#define LX_INSP_W    260

typedef struct LxRect { int32_t left, top, right, bottom; } LxRect;

typedef struct LxNode {
    int32_t kind, parent_idx, padding, gap, font_size, font_bold;
    uint32_t color_rgb;
    char id[64];
    char text[LX_TEXT_CAP];
    LxRect rect;
} LxNode;

typedef struct LxDoc {
    char win_name[64];
    char title[LX_TEXT_CAP];
    int32_t width, height, dark_theme, node_count;
    LxNode nodes[LX_MAX_NODES];
} LxDoc;

typedef struct LxBtn { LxRect rect; const char *label; int cmd; } LxBtn;
typedef struct LxRow { LxRect rect; int prop; const char *label; char value[LX_TEXT_CAP]; } LxRow;

enum {
    LX_CMD_LABEL = 1, LX_CMD_BTN, LX_CMD_INPUT, LX_CMD_CHECK,
    LX_CMD_UP, LX_CMD_DN, LX_CMD_DEL, LX_CMD_THEME, LX_CMD_UNDO, LX_CMD_SAVE
};
enum {
    LX_P_TITLE = 1, LX_P_W, LX_P_H, LX_P_ID, LX_P_TEXT, LX_P_SIZE, LX_P_PAD, LX_P_GAP, LX_P_BOLD
};

typedef struct LxCtx {
    const char *czi_path;
    LxDoc doc;
    LxDoc *undo;
    int undo_count, selected, edit_prop, drag_idx, drag_start_y, next_seq;
    char edit_buf[LX_TEXT_CAP];
    bool dirty;
    int fd;
    uint32_t win_id, gc_id, wm_proto_atom, wm_del_atom;
    int32_t win_w, win_h;
    uint8_t min_kc, max_kc, ksyms_per_kc;
    uint32_t keymap[256 * 2];
    LxBtn tbtns[10];
    int tbtn_count;
    LxRow prows[8];
    int prow_count;
} LxCtx;

static uint8_t g_lx_setup[16384];

static void lx_copy_sv(char *dst, size_t cap, StrView sv) {
    size_t n = sv.len < cap - 1u ? sv.len : cap - 1u;
    if (n > 0 && sv.data) memcpy(dst, sv.data, n);
    dst[n] = '\0';
}
static void lx_copy_cs(char *dst, size_t cap, const char *s) {
    if (!s) { dst[0] = '\0'; return; }
    size_t n = strlen(s);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, s, n); dst[n] = '\0';
}
static const char *lx_kind_name(int32_t k) {
    switch (k) {
        case LX_COL: return "column"; case LX_ROW: return "row"; case LX_LABEL: return "label";
        case LX_BUTTON: return "button"; case LX_INPUT: return "input"; case LX_CHECKBOX: return "checkbox";
        case LX_PROGRESS: return "progress"; case LX_SLIDER: return "slider";
        case LX_TEXTAREA: return "textarea"; case LX_TAB: return "tab"; case LX_LIST: return "list"; case LX_TABLE: return "table";
        default: return "label";
    }
}
static char *lx_read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    char *b = (char *)malloc((size_t)sz + 1u);
    if (!b) { fclose(f); return NULL; }
    size_t n = sz > 0 ? fread(b, 1, (size_t)sz, f) : 0;
    fclose(f); b[n] = '\0';
    if (out_len) *out_len = n;
    return b;
}
static bool lx_write_file(const char *path, const char *d, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = (len == 0) || (fwrite(d, 1, len, f) == len);
    return fclose(f) == 0 && ok;
}

static void lx_import_node(LxDoc *doc, const CziNode *cn, int32_t parent) {
    if (doc->node_count >= LX_MAX_NODES) return;
    int32_t idx = doc->node_count++;
    LxNode *ln = &doc->nodes[idx];
    memset(ln, 0, sizeof(*ln));
    if (str_eq_cstr(cn->kind, "column"))        ln->kind = LX_COL;
    else if (str_eq_cstr(cn->kind, "row"))      ln->kind = LX_ROW;
    else if (str_eq_cstr(cn->kind, "button"))   ln->kind = LX_BUTTON;
    else if (str_eq_cstr(cn->kind, "input"))    ln->kind = LX_INPUT;
    else if (str_eq_cstr(cn->kind, "checkbox")) ln->kind = LX_CHECKBOX;
    else if (str_eq_cstr(cn->kind, "progress")) ln->kind = LX_PROGRESS;
    else if (str_eq_cstr(cn->kind, "slider"))   ln->kind = LX_SLIDER;
    else if (str_eq_cstr(cn->kind, "textarea")) ln->kind = LX_TEXTAREA;
    else if (str_eq_cstr(cn->kind, "tab"))      ln->kind = LX_TAB;
    else if (str_eq_cstr(cn->kind, "list"))     ln->kind = LX_LIST;
    else if (str_eq_cstr(cn->kind, "table"))    ln->kind = LX_TABLE;
    else                                        ln->kind = LX_LABEL;
    ln->parent_idx = parent;
    ln->color_rgb = 0xFFFFFFFFu;
    lx_copy_sv(ln->id, sizeof(ln->id), cn->id);
    const CziProp *p;
    if ((p = czi_find_prop(cn->props, cn->prop_count, "padding")) && p->kind == CZI_VAL_INT) ln->padding = (int32_t)p->int_val;
    if ((p = czi_find_prop(cn->props, cn->prop_count, "gap")) && p->kind == CZI_VAL_INT) ln->gap = (int32_t)p->int_val;
    if ((p = czi_find_prop(cn->props, cn->prop_count, "size")) && p->kind == CZI_VAL_INT) ln->font_size = (int32_t)p->int_val;
    if ((p = czi_find_prop(cn->props, cn->prop_count, "value")) && p->kind == CZI_VAL_INT) ln->font_size = (int32_t)p->int_val;
    if ((p = czi_find_prop(cn->props, cn->prop_count, "weight")) && str_eq_cstr(p->str_val, "bold")) ln->font_bold = 1;
    if ((p = czi_find_prop(cn->props, cn->prop_count, "color")) && p->kind == CZI_VAL_COLOR) ln->color_rgb = p->color_rgba;
    if ((p = czi_find_prop(cn->props, cn->prop_count, "text")) && p->kind == CZI_VAL_STRING) lx_copy_sv(ln->text, sizeof(ln->text), p->str_val);
    for (size_t i = 0; i < cn->child_count; i++) lx_import_node(doc, cn->children[i], idx);
}

static bool lx_load_doc(const char *path, LxDoc *doc, DiagList *diags) {
    memset(doc, 0, sizeof(*doc));
    size_t len = 0;
    char *raw = lx_read_file(path, &len);
    if (!raw) {
        SourceSpan sp = { str_from_cstr(path), 1, 1, 0, 1 };
        diag_error(diags, 70, sp, str_view("", 0), "gagal membaca %s", path);
        return false;
    }
    Arena a; arena_init(&a, 65536u);
    CziDoc cdoc; memset(&cdoc, 0, sizeof(cdoc));
    bool ok = parse_czi(str_from_cstr(path), str_view(raw, len), &a, diags, &cdoc);
    if (ok) {
        const CziDecl *win = NULL;
        for (size_t i = 0; i < cdoc.decl_count; i++) if (!cdoc.decls[i]->is_component) { win = cdoc.decls[i]; break; }
        if (!win) ok = false;
        else {
            lx_copy_sv(doc->win_name, sizeof(doc->win_name), win->name);
            const CziProp *p;
            if ((p = czi_find_prop(win->props, win->prop_count, "title")) && p->kind == CZI_VAL_STRING) lx_copy_sv(doc->title, sizeof(doc->title), p->str_val);
            else lx_copy_sv(doc->title, sizeof(doc->title), win->name);
            doc->width  = ((p = czi_find_prop(win->props, win->prop_count, "width")) && p->kind == CZI_VAL_INT) ? (int32_t)p->int_val : 400;
            doc->height = ((p = czi_find_prop(win->props, win->prop_count, "height")) && p->kind == CZI_VAL_INT) ? (int32_t)p->int_val : 260;
            doc->dark_theme = ((p = czi_find_prop(win->props, win->prop_count, "theme")) && str_eq_cstr(p->str_val, "light")) ? 0 : 1;
            for (size_t c = 0; c < win->child_count; c++) lx_import_node(doc, win->children[c], -1);
        }
    }
    arena_destroy(&a); free(raw);
    return ok;
}

static void lx_emit_escaped(StrBuf *sb, const char *s) {
    strbuf_push_char(sb, '"');
    for (const char *p = s; *p; p++) {
        if (*p == '"' || *p == '\\') { strbuf_push_char(sb, '\\'); strbuf_push_char(sb, *p); }
        else if (*p == '\n') strbuf_push_cstr(sb, "\\n");
        else strbuf_push_char(sb, *p);
    }
    strbuf_push_char(sb, '"');
}

static void lx_emit_node(const LxDoc *doc, int32_t idx, int depth, StrBuf *sb) {
    const LxNode *n = &doc->nodes[idx];
    for (int d = 0; d < depth; d++) strbuf_push_cstr(sb, "    ");
    strbuf_push_fmt(sb, "%s(", lx_kind_name(n->kind));
    bool first = true;
    if (n->id[0]) { strbuf_push_fmt(sb, "id: %s", n->id); first = false; }
    if (n->text[0] || (n->kind >= LX_LABEL && n->kind != LX_PROGRESS && n->kind != LX_SLIDER)) {
        if (!first) strbuf_push_cstr(sb, ", ");
        strbuf_push_cstr(sb, "text: "); lx_emit_escaped(sb, n->text); first = false;
    }
    if (n->padding > 0)   { if (!first) strbuf_push_cstr(sb, ", "); strbuf_push_fmt(sb, "padding: %d", n->padding); first = false; }
    if (n->gap > 0)       { if (!first) strbuf_push_cstr(sb, ", "); strbuf_push_fmt(sb, "gap: %d", n->gap); first = false; }
    if (n->font_size > 0) {
        if (!first) strbuf_push_cstr(sb, ", ");
        if (n->kind == LX_PROGRESS || n->kind == LX_SLIDER) strbuf_push_fmt(sb, "value: %d", n->font_size);
        else strbuf_push_fmt(sb, "size: %d", n->font_size);
        first = false;
    }
    if (n->font_bold)     { if (!first) strbuf_push_cstr(sb, ", "); strbuf_push_cstr(sb, "weight: bold"); first = false; }
    if (n->color_rgb != 0xFFFFFFFFu) { if (!first) strbuf_push_cstr(sb, ", "); strbuf_push_fmt(sb, "color: #%06x", n->color_rgb & 0xFFFFFFu); }
    strbuf_push_char(sb, ')');
    if (n->kind == LX_COL || n->kind == LX_ROW) {
        strbuf_push_cstr(sb, " {\n");
        for (int32_t i = 0; i < doc->node_count; i++) if (doc->nodes[i].parent_idx == idx) lx_emit_node(doc, i, depth + 1, sb);
        for (int d = 0; d < depth; d++) strbuf_push_cstr(sb, "    ");
        strbuf_push_char(sb, '}');
    }
    strbuf_push_char(sb, '\n');
}

static void lx_serialize_czi(const LxDoc *doc, StrBuf *sb) {
    strbuf_clear(sb);
    strbuf_push_fmt(sb, "window %s(title: ", doc->win_name[0] ? doc->win_name : "MainWindow");
    lx_emit_escaped(sb, doc->title);
    strbuf_push_fmt(sb, ", width: %d, height: %d, theme: %s) {\n",
                    doc->width, doc->height, doc->dark_theme ? "dark" : "light");
    for (int32_t i = 0; i < doc->node_count; i++) if (doc->nodes[i].parent_idx < 0) lx_emit_node(doc, i, 1, sb);
    strbuf_push_cstr(sb, "}\n");
}

static void lx_push_undo(LxCtx *ctx) {
    if (!ctx->undo) return;
    if (ctx->undo_count < LX_MAX_UNDO) ctx->undo[ctx->undo_count++] = ctx->doc;
    else { memmove(ctx->undo, ctx->undo + 1, (LX_MAX_UNDO - 1) * sizeof(LxDoc)); ctx->undo[LX_MAX_UNDO - 1] = ctx->doc; }
}
static bool lx_undo(LxCtx *ctx) {
    if (!ctx->undo || ctx->undo_count <= 0) return false;
    ctx->doc = ctx->undo[--ctx->undo_count];
    if (ctx->selected >= ctx->doc.node_count) ctx->selected = -1;
    ctx->dirty = true;
    return true;
}
static int32_t lx_add_widget(LxCtx *ctx, int32_t kind, const char *id_opt, const char *text_opt) {
    if (ctx->doc.node_count >= LX_MAX_NODES) return -1;
    lx_push_undo(ctx);
    int32_t parent = -1;
    for (int32_t i = 0; i < ctx->doc.node_count; i++) if (ctx->doc.nodes[i].kind == LX_COL) { parent = i; break; }
    if (ctx->selected >= 0 && ctx->selected < ctx->doc.node_count) {
        int32_t sk = ctx->doc.nodes[ctx->selected].kind;
        parent = (sk == LX_COL || sk == LX_ROW) ? ctx->selected : ctx->doc.nodes[ctx->selected].parent_idx;
    }
    int32_t idx = ctx->doc.node_count++;
    LxNode *n = &ctx->doc.nodes[idx];
    memset(n, 0, sizeof(*n));
    n->kind = kind; n->parent_idx = parent; n->color_rgb = 0xFFFFFFFFu;
    if (id_opt && id_opt[0]) lx_copy_cs(n->id, sizeof(n->id), id_opt);
    else snprintf(n->id, sizeof(n->id), "%s%d", lx_kind_name(kind), ++ctx->next_seq);
    lx_copy_cs(n->text, sizeof(n->text), text_opt ? text_opt :
               (kind == LX_BUTTON ? "Klik" : kind == LX_INPUT ? "Input" : kind == LX_CHECKBOX ? "Opsi" : "Label Baru"));
    ctx->selected = idx; ctx->dirty = true;
    return idx;
}
static bool lx_move_sibling(LxCtx *ctx, int dir) {
    int32_t s = ctx->selected;
    if (s < 0 || s >= ctx->doc.node_count) return false;
    int32_t parent = ctx->doc.nodes[s].parent_idx, target = -1;
    if (dir < 0) { for (int32_t i = s - 1; i >= 0; i--) if (ctx->doc.nodes[i].parent_idx == parent) { target = i; break; } }
    else         { for (int32_t i = s + 1; i < ctx->doc.node_count; i++) if (ctx->doc.nodes[i].parent_idx == parent) { target = i; break; } }
    if (target < 0) return false;
    lx_push_undo(ctx);
    LxNode tmp = ctx->doc.nodes[s]; ctx->doc.nodes[s] = ctx->doc.nodes[target]; ctx->doc.nodes[target] = tmp;
    for (int32_t i = 0; i < ctx->doc.node_count; i++) {
        if (ctx->doc.nodes[i].parent_idx == s) ctx->doc.nodes[i].parent_idx = target;
        else if (ctx->doc.nodes[i].parent_idx == target) ctx->doc.nodes[i].parent_idx = s;
    }
    ctx->selected = target; ctx->dirty = true;
    return true;
}
static bool lx_delete_selected(LxCtx *ctx) {
    int32_t s = ctx->selected;
    if (s < 0 || s >= ctx->doc.node_count) return false;
    lx_push_undo(ctx);
    bool drop[LX_MAX_NODES]; memset(drop, 0, sizeof(drop)); drop[s] = true;
    bool ch = true;
    while (ch) {
        ch = false;
        for (int32_t i = 0; i < ctx->doc.node_count; i++) {
            if (!drop[i] && ctx->doc.nodes[i].parent_idx >= 0 && drop[ctx->doc.nodes[i].parent_idx]) { drop[i] = true; ch = true; }
        }
    }
    int32_t map[LX_MAX_NODES], nc = 0;
    for (int32_t i = 0; i < ctx->doc.node_count; i++) {
        if (drop[i]) { map[i] = -1; continue; }
        map[i] = nc; ctx->doc.nodes[nc++] = ctx->doc.nodes[i];
    }
    for (int32_t i = 0; i < nc; i++) {
        int32_t p = ctx->doc.nodes[i].parent_idx;
        ctx->doc.nodes[i].parent_idx = (p >= 0 && p < ctx->doc.node_count) ? map[p] : -1;
    }
    ctx->doc.node_count = nc; ctx->selected = -1; ctx->dirty = true;
    return true;
}
static bool lx_save(LxCtx *ctx) {
    StrBuf sb; strbuf_init(&sb); lx_serialize_czi(&ctx->doc, &sb);
    bool ok = lx_write_file(ctx->czi_path, sb.data ? sb.data : "", sb.len);
    strbuf_destroy(&sb);
    if (ok) { ctx->dirty = false; fprintf(stderr, "[cz design] saved %s (%d nodes)\n", ctx->czi_path, ctx->doc.node_count); }
    return ok;
}

static int32_t lx_measure_h(const LxDoc *d, int32_t idx) {
    const LxNode *n = &d->nodes[idx];
    if (n->kind == LX_LABEL) return (n->font_size > 0 ? n->font_size : 14) + 12;
    if (n->kind == LX_BUTTON || n->kind == LX_INPUT) return 38;
    if (n->kind == LX_CHECKBOX) return 30;
    if (n->kind == LX_PROGRESS) return 22;
    if (n->kind == LX_SLIDER)   return 28;
    if (n->kind == LX_TEXTAREA) return 68;
    if (n->kind == LX_TAB)      return 28;
    if (n->kind == LX_LIST)     return 64;
    if (n->kind == LX_ROW) {
        int32_t mh = 0;
        for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) { int32_t h = lx_measure_h(d, i); if (h > mh) mh = h; }
        return mh + n->padding * 2;
    }
    int32_t total = n->padding * 2, ch = 0;
    for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) { if (ch > 0) total += n->gap; total += lx_measure_h(d, i); ch++; }
    return total < 40 ? 40 : total;
}
static void lx_layout_sub(LxDoc *d, int32_t idx, LxRect box) {
    LxNode *n = &d->nodes[idx]; n->rect = box;
    if (n->kind != LX_COL && n->kind != LX_ROW) return;
    int32_t ix = box.left + n->padding, iy = box.top + n->padding, iw = (box.right - box.left) - n->padding * 2;
    if (iw < 20) iw = 20;
    int32_t cc = 0;
    for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) cc++;
    if (cc == 0) return;
    if (n->kind == LX_COL) {
        int32_t y = iy;
        for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) {
            int32_t h = lx_measure_h(d, i);
            lx_layout_sub(d, i, (LxRect){ ix, y, ix + iw, y + h });
            y += h + n->gap;
        }
    } else {
        int32_t cw = (iw - n->gap * (cc - 1)) / cc; if (cw < 20) cw = 20;
        int32_t x = ix;
        for (int32_t i = 0; i < d->node_count; i++) if (d->nodes[i].parent_idx == idx) {
            int32_t h = lx_measure_h(d, i);
            lx_layout_sub(d, i, (LxRect){ x, iy, x + cw, iy + h });
            x += cw + n->gap;
        }
    }
}
static void lx_layout_all(LxCtx *ctx) {
    static const struct { const char *lbl; int cmd; int w; } TB[10] = {
        { "+Label", LX_CMD_LABEL, 64 }, { "+Btn", LX_CMD_BTN, 54 }, { "+Input", LX_CMD_INPUT, 64 },
        { "+Check", LX_CMD_CHECK, 64 }, { "Up", LX_CMD_UP, 42 }, { "Down", LX_CMD_DN, 52 },
        { "Del", LX_CMD_DEL, 44 }, { "Theme", LX_CMD_THEME, 58 }, { "Undo", LX_CMD_UNDO, 54 }, { "Save", LX_CMD_SAVE, 58 }
    };
    int32_t x = 8; ctx->tbtn_count = 10;
    for (int i = 0; i < 10; i++) {
        ctx->tbtns[i] = (LxBtn){ { x, 7, x + TB[i].w, 37 }, TB[i].lbl, TB[i].cmd };
        x += TB[i].w + 6;
    }
    int32_t cw = ctx->win_w - LX_INSP_W;
    int32_t px = (cw - ctx->doc.width) / 2; if (px < 16) px = 16;
    int32_t py = LX_TOOLBAR_H + 36;
    LxRect area = { px, py, px + ctx->doc.width, py + ctx->doc.height };
    for (int32_t i = 0; i < ctx->doc.node_count; i++) if (ctx->doc.nodes[i].parent_idx < 0) lx_layout_sub(&ctx->doc, i, area);

    int32_t ix = cw + 12, iw = LX_INSP_W - 24, iy = LX_TOOLBAR_H + 40;
    ctx->prow_count = 0;
    if (ctx->selected < 0 || ctx->selected >= ctx->doc.node_count) {
        LxRow *r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_TITLE, "Title", "" }; lx_copy_cs(r->value, sizeof(r->value), ctx->doc.title); iy += 36;
        r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_W, "Width", "" }; snprintf(r->value, sizeof(r->value), "%d", ctx->doc.width); iy += 36;
        r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_H, "Height", "" }; snprintf(r->value, sizeof(r->value), "%d", ctx->doc.height);
    } else {
        const LxNode *n = &ctx->doc.nodes[ctx->selected];
        LxRow *r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_ID, "ID", "" }; lx_copy_cs(r->value, sizeof(r->value), n->id); iy += 36;
        r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_TEXT, "Text", "" }; lx_copy_cs(r->value, sizeof(r->value), n->text); iy += 36;
        r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_SIZE, "Size", "" }; snprintf(r->value, sizeof(r->value), "%d", n->font_size); iy += 36;
        r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_PAD, "Pad", "" }; snprintf(r->value, sizeof(r->value), "%d", n->padding); iy += 36;
        r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_GAP, "Gap", "" }; snprintf(r->value, sizeof(r->value), "%d", n->gap); iy += 36;
        r = &ctx->prows[ctx->prow_count++]; *r = (LxRow){ { ix, iy, ix + iw, iy + 28 }, LX_P_BOLD, "Bold", "" }; lx_copy_cs(r->value, sizeof(r->value), n->font_bold ? "1" : "0");
    }
}

static void lx_put_u16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void lx_put_i16(uint8_t *b, int32_t v)  { lx_put_u16(b, (uint16_t)(int16_t)v); }
static void lx_put_u32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24); }
static uint16_t lx_get_u16(const uint8_t *b) { return (uint16_t)b[0] | ((uint16_t)b[1] << 8); }
static uint32_t lx_get_u32(const uint8_t *b) { return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }

static int lx_write_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf; size_t off = 0;
    while (off < len) { ssize_t w = write(fd, p + off, len - off); if (w <= 0) return 0; off += (size_t)w; }
    return 1;
}
static int lx_read_all(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf; size_t off = 0;
    while (off < len) { ssize_t r = read(fd, p + off, len - off); if (r <= 0) return 0; off += (size_t)r; }
    return 1;
}
static void lx_set_fg(const LxCtx *c, uint32_t rgb) {
    uint8_t r[16] = { 56, 0 }; lx_put_u16(r + 2, 4); lx_put_u32(r + 4, c->gc_id); lx_put_u32(r + 8, 4u); lx_put_u32(r + 12, rgb & 0xFFFFFFu);
    (void)lx_write_all(c->fd, r, sizeof(r));
}
static void lx_fill_rect(const LxCtx *c, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb) {
    if (w <= 0 || h <= 0) return;
    lx_set_fg(c, rgb);
    uint8_t r[20] = { 70, 0 }; lx_put_u16(r + 2, 5); lx_put_u32(r + 4, c->win_id); lx_put_u32(r + 8, c->gc_id);
    lx_put_i16(r + 12, x); lx_put_i16(r + 14, y); lx_put_u16(r + 16, (uint16_t)w); lx_put_u16(r + 18, (uint16_t)h);
    (void)lx_write_all(c->fd, r, sizeof(r));
}
static void lx_draw_rect(const LxCtx *c, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb) {
    if (w <= 1 || h <= 1) return;
    lx_set_fg(c, rgb);
    uint8_t r[20] = { 67, 0 }; lx_put_u16(r + 2, 5); lx_put_u32(r + 4, c->win_id); lx_put_u32(r + 8, c->gc_id);
    lx_put_i16(r + 12, x); lx_put_i16(r + 14, y); lx_put_u16(r + 16, (uint16_t)(w - 1)); lx_put_u16(r + 18, (uint16_t)(h - 1));
    (void)lx_write_all(c->fd, r, sizeof(r));
}
static void lx_draw_text(const LxCtx *c, int32_t x, int32_t y, const char *s, uint32_t fg, uint32_t bg) {
    size_t len = s ? strlen(s) : 0; if (len == 0) return; if (len > 255u) len = 255u;
    uint8_t gc[20] = { 56, 0 }; lx_put_u16(gc + 2, 5); lx_put_u32(gc + 4, c->gc_id); lx_put_u32(gc + 8, 12u);
    lx_put_u32(gc + 12, fg & 0xFFFFFFu); lx_put_u32(gc + 16, bg & 0xFFFFFFu);
    (void)lx_write_all(c->fd, gc, sizeof(gc));
    size_t pad = (4u - (len & 3u)) & 3u, total = 16u + len + pad;
    uint8_t req[276]; memset(req, 0, total);
    req[0] = 76; req[1] = (uint8_t)len; lx_put_u16(req + 2, (uint16_t)(total / 4u));
    lx_put_u32(req + 4, c->win_id); lx_put_u32(req + 8, c->gc_id); lx_put_i16(req + 12, x); lx_put_i16(req + 14, y);
    memcpy(req + 16, s, len);
    (void)lx_write_all(c->fd, req, total);
}
static void lx_set_title(const LxCtx *c) {
    char title[LX_TEXT_CAP + 40];
    snprintf(title, sizeof(title), "Cz-lang Designer - %s%s", c->doc.title, c->dirty ? " *" : "");
    size_t len = strlen(title); if (len > 200u) len = 200u;
    size_t pad = (4u - (len & 3u)) & 3u, total = 24u + len + pad;
    uint8_t req[232]; memset(req, 0, total);
    req[0] = 18; req[1] = 0; lx_put_u16(req + 2, (uint16_t)(total / 4u));
    lx_put_u32(req + 4, c->win_id); lx_put_u32(req + 8, 39u); lx_put_u32(req + 12, 31u);
    req[16] = 8; lx_put_u32(req + 20, (uint32_t)len); memcpy(req + 24, title, len);
    (void)lx_write_all(c->fd, req, total);
}
static uint32_t lx_intern_atom(const LxCtx *c, const char *name) {
    size_t len = strlen(name), pad = (4u - (len & 3u)) & 3u, total = 8u + len + pad;
    uint8_t req[64]; if (total > sizeof(req)) return 0;
    memset(req, 0, total); req[0] = 16; lx_put_u16(req + 2, (uint16_t)(total / 4u)); lx_put_u16(req + 4, (uint16_t)len);
    memcpy(req + 8, name, len);
    if (!lx_write_all(c->fd, req, total)) return 0;
    uint8_t rep[32]; if (!lx_read_all(c->fd, rep, sizeof(rep)) || rep[0] != 1) return 0;
    return lx_get_u32(rep + 8);
}
static void lx_load_keymap(LxCtx *c) {
    if (c->max_kc <= c->min_kc) return;
    uint8_t req[8] = { 101, 0, 2, 0, c->min_kc, (uint8_t)(c->max_kc - c->min_kc + 1u), 0, 0 };
    if (!lx_write_all(c->fd, req, sizeof(req))) return;
    uint8_t hdr[32]; if (!lx_read_all(c->fd, hdr, sizeof(hdr)) || hdr[0] != 1) return;
    c->ksyms_per_kc = hdr[1];
    uint32_t extra = lx_get_u32(hdr + 4) * 4u; size_t k = 0;
    while (extra >= 4u) {
        uint8_t kb[4]; if (!lx_read_all(c->fd, kb, 4u)) return;
        extra -= 4u;
        if (c->ksyms_per_kc > 0) {
            size_t ki = k / c->ksyms_per_kc, col = k % c->ksyms_per_kc;
            if (ki < 256u && col < 2u) c->keymap[ki * 2u + col] = lx_get_u32(kb);
        }
        k++;
    }
}
static int lx_load_cookie(uint8_t out_cookie[16]) {
    const char *env_xa = getenv("XAUTHORITY");
    const char *cands[4] = { env_xa, "/tmp/.Xauthority", "/root/.Xauthority", ".Xauthority" };
    for (int ci = 0; ci < 4; ci++) {
        if (!cands[ci] || !cands[ci][0]) continue;
        int fd = open(cands[ci], O_RDONLY);
        if (fd < 0) continue;
        uint8_t buf[512]; ssize_t n = read(fd, buf, sizeof(buf)); close(fd);
        if (n <= 12) continue;
        size_t pos = 0;
        while (pos + 4u <= (size_t)n) {
            pos += 2u;
            uint16_t al = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]); pos += 2u; if (pos + al + 2u > (size_t)n) break; pos += al;
            uint16_t nl = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]); pos += 2u; if (pos + nl + 2u > (size_t)n) break; pos += nl;
            uint16_t pl = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]); pos += 2u; if (pos + pl + 2u > (size_t)n) break;
            const uint8_t *pr = buf + pos; pos += pl;
            uint16_t dl = (uint16_t)(((uint16_t)buf[pos] << 8) | buf[pos + 1]); pos += 2u; if (pos + dl > (size_t)n) break;
            const uint8_t *dd = buf + pos; pos += dl;
            if (pl == 18 && dl == 16 && memcmp(pr, "MIT-MAGIC-COOKIE-1", 18) == 0) { memcpy(out_cookie, dd, 16); return 1; }
        }
    }
    return 0;
}
static bool lx_pt_in(LxRect r, int32_t x, int32_t y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

static void lx_paint(LxCtx *c) {
    int32_t cw = c->win_w - LX_INSP_W;
    uint32_t bg = CZ_UI_CANVAS_BG_DARK, bar = CZ_UI_BAR_DARK, insp = CZ_UI_INSP_DARK, border = CZ_UI_BORDER_DARK, accent = CZ_UI_ACCENT;
    uint32_t wbg = c->doc.dark_theme ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT;
    uint32_t wfg = c->doc.dark_theme ? CZ_UI_FG_DARK : CZ_UI_FG_LIGHT;
    lx_fill_rect(c, 0, 0, c->win_w, c->win_h, bg);
    lx_fill_rect(c, 0, 0, c->win_w, LX_TOOLBAR_H, bar);
    lx_fill_rect(c, 0, LX_TOOLBAR_H - 1, c->win_w, 1, border);
    for (int i = 0; i < c->tbtn_count; i++) {
        LxRect r = c->tbtns[i].rect;
        uint32_t fill = (c->tbtns[i].cmd == LX_CMD_SAVE && c->dirty) ? 0x2563EBu : 0x334155u;
        lx_fill_rect(c, r.left, r.top, r.right - r.left, r.bottom - r.top, fill);
        lx_draw_rect(c, r.left, r.top, r.right - r.left, r.bottom - r.top, border);
        lx_draw_text(c, r.left + 8, r.top + 20, c->tbtns[i].label, 0xF8FAFCu, fill);
    }
    int32_t px = (cw - c->doc.width) / 2; if (px < 16) px = 16;
    int32_t py = LX_TOOLBAR_H + 36;
    lx_fill_rect(c, px, py - 24, c->doc.width, 24, bar);
    lx_draw_text(c, px + 8, py - 8, c->doc.title, 0xE2E8F0u, bar);
    lx_fill_rect(c, px, py, c->doc.width, c->doc.height, wbg);
    lx_draw_rect(c, px, py - 24, c->doc.width, c->doc.height + 24, (c->selected < 0) ? accent : border);
    for (int32_t i = 0; i < c->doc.node_count; i++) {
        const LxNode *n = &c->doc.nodes[i];
        LxRect r = n->rect; int32_t w = r.right - r.left, h = r.bottom - r.top;
        if (n->kind == LX_BUTTON) {
            uint32_t fill = c->doc.dark_theme ? 0x1E293Bu : 0xE2E8F0u;
            lx_fill_rect(c, r.left, r.top, w, h, fill); lx_draw_rect(c, r.left, r.top, w, h, border);
            lx_draw_text(c, r.left + 10, r.top + h / 2 + 4, n->text, wfg, fill);
        } else if (n->kind == LX_INPUT) {
            uint32_t fill = c->doc.dark_theme ? 0x0F172Au : 0xFFFFFFu;
            lx_fill_rect(c, r.left, r.top, w, h, fill); lx_draw_rect(c, r.left, r.top, w, h, border);
            lx_draw_text(c, r.left + 8, r.top + h / 2 + 4, n->text, wfg, fill);
        } else if (n->kind == LX_CHECKBOX) {
            lx_draw_rect(c, r.left + 2, r.top + 6, 16, 16, border);
            lx_draw_text(c, r.left + 24, r.top + h / 2 + 4, n->text, wfg, wbg);
        } else if (n->kind == LX_LABEL) {
            uint32_t tc = (n->color_rgb != 0xFFFFFFFFu) ? (n->color_rgb & 0xFFFFFFu) : wfg;
            lx_draw_text(c, r.left, r.top + h / 2 + 4, n->text, tc, wbg);
        } else if (n->kind == LX_PROGRESS || n->kind == LX_SLIDER) {
            int32_t pct = (n->font_size >= 0 && n->font_size <= 100) ? n->font_size : 50;
            uint32_t tbg = c->doc.dark_theme ? 0x1E293Bu : 0xE2E8F0u;
            if (n->kind == LX_PROGRESS) {
                lx_fill_rect(c, r.left, r.top + 3, w, h - 6, tbg);
                lx_draw_rect(c, r.left, r.top + 3, w, h - 6, border);
                int32_t fw = ((w - 4) * pct) / 100;
                if (fw > 0) lx_fill_rect(c, r.left + 2, r.top + 5, fw, h - 10, accent);
            } else {
                int32_t cy = r.top + h / 2, tw = w > 12 ? (w - 12) : w;
                int32_t kx = r.left + 6 + (tw * pct) / 100;
                lx_fill_rect(c, r.left + 6, cy - 3, tw, 6, border);
                lx_fill_rect(c, r.left + 6, cy - 3, kx - (r.left + 6), 6, accent);
                lx_fill_rect(c, kx - 5, cy - 6, 10, 12, accent);
            }
        } else if (n->kind == LX_TEXTAREA || n->kind == LX_LIST) {
            uint32_t fill = c->doc.dark_theme ? 0x0F172Au : 0xFFFFFFu;
            lx_fill_rect(c, r.left, r.top, w, h, fill); lx_draw_rect(c, r.left, r.top, w, h, border);
            if (n->kind == LX_LIST) {
                for (int32_t ly = r.top + 22; ly < r.bottom - 4; ly += 22) lx_fill_rect(c, r.left + 2, ly, w - 4, 1, border);
            }
            lx_draw_text(c, r.left + 8, r.top + 16, n->text, wfg, fill);
        } else if (n->kind == LX_TAB) {
            uint32_t fill = c->doc.dark_theme ? 0x1E293Bu : 0xF1F5F9u;
            lx_fill_rect(c, r.left, r.top, w, h, fill);
            lx_fill_rect(c, r.left, r.bottom - 2, w, 2, accent);
            lx_draw_text(c, r.left + 8, r.top + h / 2 + 4, n->text, wfg, fill);
        } else {
            lx_draw_rect(c, r.left, r.top, w, h, c->doc.dark_theme ? 0x1E293Bu : 0xCBD5E1u);
        }
        if (i == c->selected) lx_draw_rect(c, r.left, r.top, w, h, accent);
    }
    lx_fill_rect(c, cw, LX_TOOLBAR_H, LX_INSP_W, c->win_h - LX_TOOLBAR_H, insp);
    lx_fill_rect(c, cw, LX_TOOLBAR_H, 1, c->win_h - LX_TOOLBAR_H, border);
    lx_draw_text(c, cw + 12, LX_TOOLBAR_H + 24, (c->selected < 0) ? "Inspector: Window" : "Inspector: Widget", accent, insp);
    for (int i = 0; i < c->prow_count; i++) {
        const LxRow *pr = &c->prows[i]; int32_t w = pr->rect.right - pr->rect.left, h = pr->rect.bottom - pr->rect.top;
        bool ed = (c->edit_prop == pr->prop);
        uint32_t fill = ed ? 0x1E3A5Fu : 0x1E293Bu;
        lx_fill_rect(c, pr->rect.left, pr->rect.top, w, h, fill);
        lx_draw_rect(c, pr->rect.left, pr->rect.top, w, h, ed ? accent : border);
        char line[LX_TEXT_CAP + 40]; snprintf(line, sizeof(line), "%s: %s", pr->label, ed ? c->edit_buf : pr->value);
        lx_draw_text(c, pr->rect.left + 8, pr->rect.top + 18, line, 0xF8FAFCu, fill);
    }
}

static void lx_commit_edit(LxCtx *c) {
    if (!c->edit_prop) return;
    lx_push_undo(c);
    switch (c->edit_prop) {
        case LX_P_TITLE: lx_copy_cs(c->doc.title, sizeof(c->doc.title), c->edit_buf); break;
        case LX_P_W: { int v = 0; if (cz_parse_int_checked(c->edit_buf, &v) && v >= 160 && v <= 1600) c->doc.width = v; break; }
        case LX_P_H: { int v = 0; if (cz_parse_int_checked(c->edit_buf, &v) && v >= 120 && v <= 1200) c->doc.height = v; break; }
        case LX_P_ID:   if (c->selected >= 0) lx_copy_cs(c->doc.nodes[c->selected].id, sizeof(c->doc.nodes[c->selected].id), c->edit_buf); break;
        case LX_P_TEXT: if (c->selected >= 0) lx_copy_cs(c->doc.nodes[c->selected].text, sizeof(c->doc.nodes[c->selected].text), c->edit_buf); break;
        case LX_P_SIZE: if (c->selected >= 0) { int v = 0; if (cz_parse_int_checked(c->edit_buf, &v)) c->doc.nodes[c->selected].font_size = v; } break;
        case LX_P_PAD:  if (c->selected >= 0) { int v = 0; if (cz_parse_int_checked(c->edit_buf, &v)) c->doc.nodes[c->selected].padding = v; } break;
        case LX_P_GAP:  if (c->selected >= 0) { int v = 0; if (cz_parse_int_checked(c->edit_buf, &v)) c->doc.nodes[c->selected].gap = v; } break;
        case LX_P_BOLD: if (c->selected >= 0) { int v = 0; c->doc.nodes[c->selected].font_bold = (cz_parse_int_checked(c->edit_buf, &v) && v) ? 1 : 0; } break;
        default: break;
    }
    c->edit_prop = 0; c->dirty = true;
}

static void lx_cairo_paint(const CzCairoApi *ca, void *cr, LxCtx *c) {
    int32_t cw = c->win_w - LX_INSP_W;
    int dark = c->doc.dark_theme;
    uint32_t wbg     = dark ? CZ_UI_BG_DARK        : CZ_UI_BG_LIGHT;
    uint32_t wfg     = dark ? CZ_UI_FG_DARK        : CZ_UI_FG_LIGHT;
    uint32_t btn_bg  = dark ? CZ_UI_BTN_BG_DARK    : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_bg  = dark ? CZ_UI_INP_BG_DARK    : CZ_UI_INP_BG_LIGHT;
    uint32_t wbrd    = dark ? CZ_UI_BORDER_DARK    : CZ_UI_BORDER_LIGHT;
    uint32_t tab_idl = dark ? CZ_UI_BAR_DARK       : CZ_UI_TAB_IDLE_LIGHT;

    ca->push_group(cr);
    ca->set_antialias(cr, 4);
    cz_cairo_fill_rect(ca, cr, 0.0, 0.0, (double)c->win_w, (double)c->win_h, CZ_UI_CANVAS_BG_DARK);
    cz_cairo_fill_rect(ca, cr, 0.0, 0.0, (double)c->win_w, (double)LX_TOOLBAR_H, CZ_UI_BAR_DARK);
    cz_cairo_fill_rect(ca, cr, 0.0, (double)(LX_TOOLBAR_H - 1), (double)c->win_w, 1.0, CZ_UI_BORDER_DARK);
    for (int i = 0; i < c->tbtn_count; i++) {
        LxRect r = c->tbtns[i].rect;
        int save_hot = (c->tbtns[i].cmd == LX_CMD_SAVE && c->dirty);
        cz_cairo_round_rect(ca, cr, (double)r.left, (double)r.top, (double)(r.right - r.left), (double)(r.bottom - r.top),
                            (double)CZ_UI_RADIUS_BTN, save_hot ? CZ_UI_ACCENT : CZ_UI_BTN_HV_DARK, 1,
                            save_hot ? CZ_UI_ACCENT : CZ_UI_BORDER_DARK, 1.0);
        cz_cairo_text(ca, cr, c->tbtns[i].label, (double)r.left, (double)r.top,
                      (double)(r.right - r.left), (double)(r.bottom - r.top), 12.0, save_hot, CZ_UI_FG_DARK, 1);
    }
    int32_t px = (cw - c->doc.width) / 2; if (px < 16) px = 16;
    int32_t py = LX_TOOLBAR_H + 36;
    cz_cairo_fill_rect(ca, cr, (double)px, (double)(py - 24), (double)c->doc.width, 24.0, CZ_UI_BAR_DARK);
    cz_cairo_text(ca, cr, c->doc.title, (double)(px + 8), (double)(py - 24), (double)(c->doc.width - 16), 24.0, 12.0, 1, CZ_UI_FG_DARK, 0);
    cz_cairo_round_rect(ca, cr, (double)px, (double)py, (double)c->doc.width, (double)c->doc.height,
                        (double)CZ_UI_RADIUS_AREA, wbg, 1, (c->selected < 0) ? CZ_UI_ACCENT : CZ_UI_BORDER_DARK, 1.0);

    for (int32_t i = 0; i < c->doc.node_count; i++) {
        const LxNode *n = &c->doc.nodes[i];
        double x = (double)n->rect.left, y = (double)n->rect.top;
        double w = (double)(n->rect.right - n->rect.left), h = (double)(n->rect.bottom - n->rect.top);
        if (w <= 0.0 || h <= 0.0) continue;
        if (n->kind == LX_BUTTON) {
            cz_cairo_round_rect(ca, cr, x, y, w, h, (double)CZ_UI_RADIUS_BTN, btn_bg, 1, wbrd, 1.0);
            cz_cairo_text(ca, cr, n->text, x + 4.0, y, w - 8.0, h, 12.5, 1, wfg, 1);
        } else if (n->kind == LX_INPUT) {
            cz_cairo_round_rect(ca, cr, x, y, w, h, (double)CZ_UI_RADIUS_INPUT, inp_bg, 1, wbrd, 1.0);
            cz_cairo_text(ca, cr, n->text, x + 8.0, y, w - 16.0, h, 12.5, 0, wfg, 0);
        } else if (n->kind == LX_CHECKBOX) {
            cz_cairo_round_rect(ca, cr, x + 2.0, y + h * 0.5 - 8.0, 16.0, 16.0, (double)CZ_UI_RADIUS_CHECK,
                                dark ? btn_bg : CZ_UI_INP_BG_LIGHT, 1, wbrd, 1.0);
            cz_cairo_text(ca, cr, n->text, x + 26.0, y, w - 26.0, h, 12.5, 0, wfg, 0);
        } else if (n->kind == LX_LABEL) {
            uint32_t tc = (n->color_rgb != 0xFFFFFFFFu) ? (n->color_rgb & 0xFFFFFFu) : wfg;
            cz_cairo_text(ca, cr, n->text, x, y, w, h, 13.0, n->font_bold, tc, 0);
        } else if (n->kind == LX_PROGRESS || n->kind == LX_SLIDER) {
            int32_t pct = (n->font_size >= 0 && n->font_size <= 100) ? n->font_size : 50;
            if (n->kind == LX_PROGRESS) {
                cz_cairo_round_rect(ca, cr, x, y + 3.0, w, h - 6.0, (double)CZ_UI_RADIUS_PROG, btn_bg, 1, wbrd, 1.0);
                double fw = ((w - 5.0) * (double)pct) / 100.0;
                if (fw > 2.0) cz_cairo_round_rect(ca, cr, x + 2.5, y + 5.0, fw, h - 10.0, 3.0, CZ_UI_ACCENT, 1, 0u, 0.0);
            } else {
                double cy = y + h * 0.5, tw = (w > 14.0) ? (w - 14.0) : w;
                double kx = x + 7.0 + (tw * (double)pct) / 100.0;
                cz_cairo_round_rect(ca, cr, x + 7.0, cy - 3.0, tw, 6.0, 3.0, dark ? CZ_UI_BTN_HV_DARK : btn_bg, 1, 0u, 0.0);
                if (kx > x + 7.0) cz_cairo_round_rect(ca, cr, x + 7.0, cy - 3.0, kx - (x + 7.0), 6.0, 3.0, CZ_UI_ACCENT, 1, 0u, 0.0);
                cz_cairo_circle(ca, cr, kx, cy, 7.0, CZ_UI_ACCENT_TEXT, CZ_UI_ACCENT, 2.0);
            }
        } else if (n->kind == LX_TEXTAREA || n->kind == LX_LIST) {
            cz_cairo_round_rect(ca, cr, x, y, w, h, (double)CZ_UI_RADIUS_AREA, inp_bg, 1, wbrd, 1.0);
            if (n->kind == LX_LIST) {
                for (double ly = y + (double)CZ_UI_LIST_ROW_H; ly < y + h - 4.0; ly += (double)CZ_UI_LIST_ROW_H)
                    cz_cairo_fill_rect(ca, cr, x + 2.0, ly, w - 4.0, 1.0, dark ? CZ_UI_BAR_DARK : CZ_UI_BTN_BG_LIGHT);
            }
            cz_cairo_text(ca, cr, n->text, x + 8.0, y + 5.0, w - 16.0, h - 9.0, 11.5, 0, wfg, 2);
        } else if (n->kind == LX_TAB) {
            cz_cairo_fill_rect(ca, cr, x, y, w, h, tab_idl);
            cz_cairo_fill_rect(ca, cr, x, y + h - 2.5, w, 2.5, CZ_UI_ACCENT);
            cz_cairo_text(ca, cr, n->text, x + 8.0, y, w - 16.0, h - 2.0, 12.0, 1, wfg, 0);
        } else {
            cz_cairo_round_rect(ca, cr, x, y, w, h, 2.0, 0u, 0, CZ_UI_BORDER_DARK, 1.0);
        }
        if (i == c->selected) cz_cairo_round_rect(ca, cr, x - 2.0, y - 2.0, w + 4.0, h + 4.0, 4.0, 0u, 0, CZ_UI_ACCENT, 2.0);
    }

    cz_cairo_fill_rect(ca, cr, (double)cw, (double)LX_TOOLBAR_H, (double)LX_INSP_W, (double)(c->win_h - LX_TOOLBAR_H), CZ_UI_INSP_DARK);
    cz_cairo_fill_rect(ca, cr, (double)cw, (double)LX_TOOLBAR_H, 1.0, (double)(c->win_h - LX_TOOLBAR_H), CZ_UI_BORDER_DARK);
    cz_cairo_text(ca, cr, (c->selected < 0) ? "Window" : "Widget", (double)(cw + 12), (double)(LX_TOOLBAR_H + 8),
                  (double)(LX_INSP_W - 24), 22.0, 13.0, 1, 0x93C5FDu, 0);
    for (int i = 0; i < c->prow_count; i++) {
        const LxRow *pr = &c->prows[i];
        bool ed = (c->edit_prop == pr->prop);
        cz_cairo_round_rect(ca, cr, (double)pr->rect.left, (double)pr->rect.top,
                            (double)(pr->rect.right - pr->rect.left), (double)(pr->rect.bottom - pr->rect.top),
                            4.0, ed ? CZ_UI_TAB_ACT_DARK : CZ_UI_BAR_DARK, 1, ed ? CZ_UI_ACCENT : CZ_UI_BORDER_DARK, 1.0);
        char line[LX_TEXT_CAP + 40];
        snprintf(line, sizeof(line), "%s: %s%s", pr->label, ed ? c->edit_buf : pr->value, ed ? "|" : "");
        cz_cairo_text(ca, cr, line, (double)(pr->rect.left + 8), (double)pr->rect.top,
                      (double)(pr->rect.right - pr->rect.left - 16), (double)(pr->rect.bottom - pr->rect.top), 11.5, 0, CZ_UI_FG_DARK, 0);
    }
    ca->pop_group_to_source(cr);
    ca->paint(cr);
}

static int lx_run_cairo_gui(LxCtx *ctx) {
    CzCairoApi ca; memset(&ca, 0, sizeof(ca));
    if (!cz_cairo_load(&ca)) return -1;
    void *dpy = ca.XOpenDisplay(NULL);
    if (!dpy) { dlclose(ca.xlib); dlclose(ca.cairo); return -1; }
    int scr = ca.XDefaultScreen(dpy);
    ctx->win_w = 820; ctx->win_h = 560;
    unsigned long win = ca.XCreateSimpleWindow(dpy, ca.XRootWindow(dpy, scr), 0, 0,
        (unsigned int)ctx->win_w, (unsigned int)ctx->win_h, 0, 0, CZ_UI_CANVAS_BG_DARK);
    ca.XSelectInput(dpy, win, CZ_X_EVENT_MASK);
    ca.XStoreName(dpy, win, "Cz-lang Designer");
    {
        uint32_t px[32 * 32];
        cz_ui_fill_default_icon32(px);
        cz_cairo_set_window_icon(&ca, dpy, win, px);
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
    lx_layout_all(ctx); ca.XMapWindow(dpy, win); ca.XFlush(dpy);
    for (;;) {
        CzXEvent ev; memset(&ev, 0, sizeof(ev));
        ca.XNextEvent(dpy, &ev);
        if (ev.type == CZ_X_EXPOSE) { lx_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf); }
        else if (ev.type == CZ_X_CONFIGURE) {
            ctx->win_w = ev.conf.width; ctx->win_h = ev.conf.height;
            ca.xlib_surface_set_size(surf, ctx->win_w, ctx->win_h);
            lx_layout_all(ctx); lx_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
        } else if (ev.type == CZ_X_CLIENT_MESSAGE && (unsigned long)ev.cli.l[0] == wm_del) { break; }
        else if (ev.type == CZ_X_BUTTON_PRESS) {
            int32_t mx = ev.key.x, my = ev.key.y;
            if (ctx->edit_prop) lx_commit_edit(ctx);
            bool hit = false;
            for (int i = 0; i < ctx->tbtn_count; i++) if (lx_pt_in(ctx->tbtns[i].rect, mx, my)) {
                hit = true;
                switch (ctx->tbtns[i].cmd) {
                    case LX_CMD_LABEL: lx_add_widget(ctx, LX_LABEL, NULL, NULL); break;
                    case LX_CMD_BTN:   lx_add_widget(ctx, LX_BUTTON, NULL, NULL); break;
                    case LX_CMD_INPUT: lx_add_widget(ctx, LX_INPUT, NULL, NULL); break;
                    case LX_CMD_CHECK: lx_add_widget(ctx, LX_CHECKBOX, NULL, NULL); break;
                    case LX_CMD_UP:    lx_move_sibling(ctx, -1); break;
                    case LX_CMD_DN:    lx_move_sibling(ctx, 1); break;
                    case LX_CMD_DEL:   lx_delete_selected(ctx); break;
                    case LX_CMD_THEME: lx_push_undo(ctx); ctx->doc.dark_theme = !ctx->doc.dark_theme; ctx->dirty = true; break;
                    case LX_CMD_UNDO:  lx_undo(ctx); break;
                    case LX_CMD_SAVE:  lx_save(ctx); break;
                    default: break;
                }
                break;
            }
            if (!hit && mx >= ctx->win_w - LX_INSP_W) {
                for (int i = 0; i < ctx->prow_count; i++) if (lx_pt_in(ctx->prows[i].rect, mx, my)) {
                    ctx->edit_prop = ctx->prows[i].prop; lx_copy_cs(ctx->edit_buf, sizeof(ctx->edit_buf), ctx->prows[i].value); hit = true; break;
                }
            }
            if (!hit) {
                ctx->selected = -1;
                for (int32_t i = ctx->doc.node_count - 1; i >= 0; i--) if (lx_pt_in(ctx->doc.nodes[i].rect, mx, my)) {
                    ctx->selected = i; ctx->drag_idx = i; ctx->drag_start_y = my; break;
                }
            }
            lx_layout_all(ctx); lx_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
        } else if (ev.type == CZ_X_BUTTON_RELEASE && ctx->drag_idx >= 0) {
            int32_t my = ev.key.y;
            if (my - ctx->drag_start_y > 24) lx_move_sibling(ctx, 1);
            else if (ctx->drag_start_y - my > 24) lx_move_sibling(ctx, -1);
            ctx->drag_idx = -1; lx_layout_all(ctx); lx_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
        } else if (ev.type == CZ_X_KEY_PRESS) {
            char buf[32]; unsigned long ks = 0;
            int n = ca.XLookupString(&ev.key, buf, (int)sizeof(buf) - 1, &ks, NULL);
            if ((ev.key.state & 4u) && (ks == 's' || ks == 'S')) { lx_save(ctx); }
            else if (ctx->edit_prop) {
                size_t el = strlen(ctx->edit_buf);
                if (ks == 0xFF0Du) { lx_commit_edit(ctx); lx_layout_all(ctx); }
                else if (ks == 0xFF1Bu) { ctx->edit_prop = 0; }
                else if (ks == 0xFF08u && el > 0) { ctx->edit_buf[el - 1u] = '\0'; }
                else if (n > 0 && (unsigned char)buf[0] >= 0x20u && el + (size_t)n < sizeof(ctx->edit_buf)) {
                    memcpy(ctx->edit_buf + el, buf, (size_t)n); ctx->edit_buf[el + (size_t)n] = '\0';
                }
            }
            lx_cairo_paint(&ca, cr, ctx); ca.surface_flush(surf);
        }
        ca.XFlush(dpy);
    }
    ca.destroy(cr); ca.surface_destroy(surf); ca.XCloseDisplay(dpy);
    dlclose(ca.xlib); dlclose(ca.cairo);
    return 0;
}

static int lx_run_x11_gui(LxCtx *ctx) {
    int cairo_rc = lx_run_cairo_gui(ctx);
    if (cairo_rc >= 0) return cairo_rc;
    ctx->fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (ctx->fd < 0) { fprintf(stderr, "error: tidak dapat membuat socket X11\n"); return 2; }
    struct sockaddr_un addr; memset(&addr, 0, sizeof(addr)); addr.sun_family = AF_UNIX;
    const char *sp = "/tmp/.X11-unix/X0"; memcpy(addr.sun_path, sp, strlen(sp));
    if (connect(ctx->fd, (struct sockaddr *)&addr, (socklen_t)(sizeof(addr.sun_family) + strlen(sp) + 1u)) != 0) {
        fprintf(stderr, "info: server X11 tidak aktif di %s (gunakan --headless-test)\n", sp);
        close(ctx->fd); ctx->fd = -1; return 3;
    }
    uint8_t cookie[16];
    if (lx_load_cookie(cookie)) {
        uint8_t req[48]; memset(req, 0, sizeof(req));
        req[0] = 'l'; lx_put_u16(req + 2, 11); lx_put_u16(req + 6, 18); lx_put_u16(req + 8, 16);
        memcpy(req + 12, "MIT-MAGIC-COOKIE-1", 18); memcpy(req + 32, cookie, 16);
        if (!lx_write_all(ctx->fd, req, sizeof(req))) { close(ctx->fd); return 4; }
    } else {
        uint8_t req[12] = { 'l', 0, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        if (!lx_write_all(ctx->fd, req, sizeof(req))) { close(ctx->fd); return 4; }
    }
    uint8_t shdr[8]; if (!lx_read_all(ctx->fd, shdr, sizeof(shdr)) || shdr[0] != 1) { close(ctx->fd); return 5; }
    uint32_t slen = (uint32_t)lx_get_u16(shdr + 6) * 4u;
    uint32_t keep = slen < sizeof(g_lx_setup) ? slen : (uint32_t)sizeof(g_lx_setup);
    if (!lx_read_all(ctx->fd, g_lx_setup, keep)) { close(ctx->fd); return 6; }
    uint32_t rem = slen - keep; uint8_t sink[256];
    while (rem > 0) { uint32_t ch = rem < sizeof(sink) ? rem : (uint32_t)sizeof(sink); if (!lx_read_all(ctx->fd, sink, ch)) { close(ctx->fd); return 6; } rem -= ch; }
    uint32_t rid_base = lx_get_u32(g_lx_setup + 4);
    ctx->min_kc = g_lx_setup[26]; ctx->max_kc = g_lx_setup[27];
    uint16_t vlen = lx_get_u16(g_lx_setup + 16); uint8_t nfmt = g_lx_setup[21];
    size_t scr_off = 32u + ((vlen + 3u) & ~3u) + (size_t)nfmt * 8u;
    if (scr_off + 40u > keep) { close(ctx->fd); return 7; }
    const uint8_t *scr = g_lx_setup + scr_off;
    uint32_t root_win = lx_get_u32(scr + 0), root_vis = lx_get_u32(scr + 32); uint8_t root_depth = scr[38];
    ctx->win_id = rid_base | 1u; ctx->gc_id = rid_base | 2u; ctx->win_w = 820; ctx->win_h = 560;

    uint8_t cw[40]; memset(cw, 0, sizeof(cw));
    cw[0] = 1; cw[1] = root_depth; lx_put_u16(cw + 2, 10);
    lx_put_u32(cw + 4, ctx->win_id); lx_put_u32(cw + 8, root_win);
    lx_put_u16(cw + 16, (uint16_t)ctx->win_w); lx_put_u16(cw + 18, (uint16_t)ctx->win_h);
    lx_put_u16(cw + 22, 1); lx_put_u32(cw + 24, root_vis);
    lx_put_u32(cw + 28, 0x00000002u | 0x00000800u); lx_put_u32(cw + 32, 0x0B1220u);
    lx_put_u32(cw + 36, 0x00000001u | 0x00000004u | 0x00000008u | 0x00008000u | 0x00020000u);
    if (!lx_write_all(ctx->fd, cw, sizeof(cw))) { close(ctx->fd); return 8; }
    uint8_t gc[16] = { 55, 0 }; lx_put_u16(gc + 2, 4); lx_put_u32(gc + 4, ctx->gc_id); lx_put_u32(gc + 8, ctx->win_id);
    if (!lx_write_all(ctx->fd, gc, sizeof(gc))) { close(ctx->fd); return 8; }
    ctx->wm_proto_atom = lx_intern_atom(ctx, "WM_PROTOCOLS");
    ctx->wm_del_atom   = lx_intern_atom(ctx, "WM_DELETE_WINDOW");
    if (ctx->wm_proto_atom && ctx->wm_del_atom) {
        uint8_t cp[28]; memset(cp, 0, sizeof(cp)); cp[0] = 18; lx_put_u16(cp + 2, 7);
        lx_put_u32(cp + 4, ctx->win_id); lx_put_u32(cp + 8, ctx->wm_proto_atom); lx_put_u32(cp + 12, 4u);
        cp[16] = 32; lx_put_u32(cp + 20, 1u); lx_put_u32(cp + 24, ctx->wm_del_atom);
        (void)lx_write_all(ctx->fd, cp, sizeof(cp));
    }
    lx_load_keymap(ctx); lx_layout_all(ctx); lx_set_title(ctx);
    {
        uint32_t ic_atom = lx_intern_atom(ctx, "_NET_WM_ICON");
        if (ic_atom) {
            uint32_t px[32 * 32];
            cz_ui_fill_default_icon32(px);
            uint8_t req[24u + (2u + 32u * 32u) * 4u];
            memset(req, 0, 24u);
            req[0] = 18; lx_put_u16(req + 2, (uint16_t)(sizeof(req) / 4u));
            lx_put_u32(req + 4, ctx->win_id); lx_put_u32(req + 8, ic_atom); lx_put_u32(req + 12, 6u);
            req[16] = 32; lx_put_u32(req + 20, 2u + 32u * 32u);
            lx_put_u32(req + 24, 32u); lx_put_u32(req + 28, 32u);
            for (int i = 0; i < 32 * 32; i++) lx_put_u32(req + 32u + (size_t)i * 4u, px[i]);
            (void)lx_write_all(ctx->fd, req, sizeof(req));
        }
    }
    uint8_t mapw[8] = { 8, 0, 2, 0 }; lx_put_u32(mapw + 4, ctx->win_id);
    (void)lx_write_all(ctx->fd, mapw, sizeof(mapw));

    uint8_t ev[32];
    while (lx_read_all(ctx->fd, ev, sizeof(ev))) {
        uint8_t type = ev[0] & 0x7Fu;
        if (type == 12) { lx_paint(ctx); } /* Expose */
        else if (type == 22) { /* ConfigureNotify */
            ctx->win_w = (int32_t)lx_get_u16(ev + 20); ctx->win_h = (int32_t)lx_get_u16(ev + 22);
            lx_layout_all(ctx); lx_paint(ctx);
        } else if (type == 33 && lx_get_u32(ev + 12) == ctx->wm_del_atom) { break; }
        else if (type == 4) { /* ButtonPress */
            int32_t mx = (int16_t)lx_get_u16(ev + 24), my = (int16_t)lx_get_u16(ev + 26);
            if (ctx->edit_prop) lx_commit_edit(ctx);
            bool hit = false;
            for (int i = 0; i < ctx->tbtn_count; i++) if (lx_pt_in(ctx->tbtns[i].rect, mx, my)) {
                hit = true;
                switch (ctx->tbtns[i].cmd) {
                    case LX_CMD_LABEL: lx_add_widget(ctx, LX_LABEL, NULL, NULL); break;
                    case LX_CMD_BTN:   lx_add_widget(ctx, LX_BUTTON, NULL, NULL); break;
                    case LX_CMD_INPUT: lx_add_widget(ctx, LX_INPUT, NULL, NULL); break;
                    case LX_CMD_CHECK: lx_add_widget(ctx, LX_CHECKBOX, NULL, NULL); break;
                    case LX_CMD_UP:    lx_move_sibling(ctx, -1); break;
                    case LX_CMD_DN:    lx_move_sibling(ctx, 1); break;
                    case LX_CMD_DEL:   lx_delete_selected(ctx); break;
                    case LX_CMD_THEME: lx_push_undo(ctx); ctx->doc.dark_theme = !ctx->doc.dark_theme; ctx->dirty = true; break;
                    case LX_CMD_UNDO:  lx_undo(ctx); break;
                    case LX_CMD_SAVE:  lx_save(ctx); break;
                    default: break;
                }
                break;
            }
            if (!hit && mx >= ctx->win_w - LX_INSP_W) {
                for (int i = 0; i < ctx->prow_count; i++) if (lx_pt_in(ctx->prows[i].rect, mx, my)) {
                    ctx->edit_prop = ctx->prows[i].prop; lx_copy_cs(ctx->edit_buf, sizeof(ctx->edit_buf), ctx->prows[i].value); hit = true; break;
                }
            }
            if (!hit) {
                ctx->selected = -1;
                for (int32_t i = ctx->doc.node_count - 1; i >= 0; i--) if (lx_pt_in(ctx->doc.nodes[i].rect, mx, my)) {
                    ctx->selected = i; ctx->drag_idx = i; ctx->drag_start_y = my; break;
                }
            }
            lx_layout_all(ctx); lx_set_title(ctx); lx_paint(ctx);
        } else if (type == 5) { /* ButtonRelease */
            if (ctx->drag_idx >= 0) {
                int32_t my = (int16_t)lx_get_u16(ev + 26);
                if (my - ctx->drag_start_y > 24) lx_move_sibling(ctx, 1);
                else if (ctx->drag_start_y - my > 24) lx_move_sibling(ctx, -1);
                ctx->drag_idx = -1; lx_layout_all(ctx); lx_set_title(ctx); lx_paint(ctx);
            }
        } else if (type == 2) { /* KeyPress */
            uint8_t kc = ev[1]; uint16_t state = lx_get_u16(ev + 28);
            uint32_t ks = (state & 1u) ? ctx->keymap[(size_t)kc * 2u + 1u] : ctx->keymap[(size_t)kc * 2u];
            if ((state & 4u) && (ks == 's' || ks == 'S')) { lx_save(ctx); lx_set_title(ctx); lx_paint(ctx); }
            else if (ctx->edit_prop) {
                size_t el = strlen(ctx->edit_buf);
                if (ks == 0xFF0Du) { lx_commit_edit(ctx); lx_layout_all(ctx); lx_set_title(ctx); lx_paint(ctx); }
                else if (ks == 0xFF1Bu) { ctx->edit_prop = 0; lx_paint(ctx); }
                else if (ks == 0xFF08u && el > 0) { ctx->edit_buf[el - 1u] = '\0'; lx_paint(ctx); }
                else if (ks >= 0x20u && ks <= 0x7Eu && el + 1u < sizeof(ctx->edit_buf)) {
                    ctx->edit_buf[el] = (char)ks; ctx->edit_buf[el + 1u] = '\0'; lx_paint(ctx);
                }
            }
        }
    }
    close(ctx->fd); ctx->fd = -1;
    return 0;
}

int driver_design(const BuildOptions *opts, const char *input_path) {
    LxCtx *ctx = (LxCtx *)calloc(1, sizeof(LxCtx));
    if (!ctx) return 1;
    ctx->undo = (LxDoc *)calloc(LX_MAX_UNDO, sizeof(LxDoc));
    ctx->czi_path = input_path; ctx->selected = -1; ctx->drag_idx = -1; ctx->fd = -1;
    DiagList diags; diag_init(&diags);
    if (!lx_load_doc(input_path, &ctx->doc, &diags)) {
        StrBuf sb; strbuf_init(&sb); diag_format_all(&diags, &sb);
        if (sb.data) fputs(sb.data, stderr);
        strbuf_destroy(&sb); diag_destroy(&diags); free(ctx->undo); free(ctx); return 1;
    }
    diag_destroy(&diags);
    if (opts && opts->headless_test) {
        int32_t orig = ctx->doc.node_count;
        if (lx_add_widget(ctx, LX_BUTTON, "btnProbe", "Probe") < 0) { free(ctx->undo); free(ctx); return 2; }
        lx_move_sibling(ctx, -1); lx_undo(ctx); lx_undo(ctx);
        if (ctx->doc.node_count != orig) { free(ctx->undo); free(ctx); return 3; }
        lx_add_widget(ctx, LX_BUTTON, "btnProbe", "Probe");
        StrBuf out; strbuf_init(&out); lx_serialize_czi(&ctx->doc, &out);
        Arena a; arena_init(&a, 65536u); DiagList rtd; diag_init(&rtd); CziDoc rep; memset(&rep, 0, sizeof(rep));
        bool ok = parse_czi(str_from_cstr(input_path), strbuf_view(&out), &a, &rtd, &rep);
        int rc = (ok && rtd.error_count == 0) ? 0 : 4;
        if (rc == 0) printf("DESIGN_OK:platform=linux,nodes=%d,roundtrip=pass\n", ctx->doc.node_count);
        arena_destroy(&a); diag_destroy(&rtd); strbuf_destroy(&out); free(ctx->undo); free(ctx); return rc;
    }
    int rc = lx_run_x11_gui(ctx);
    free(ctx->undo); free(ctx);
    return rc;
}

#endif
