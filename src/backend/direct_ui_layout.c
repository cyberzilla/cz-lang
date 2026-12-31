#include "direct_internal.h"
#include "../common/ui_theme.h"

uint32_t rgb_to_cref(uint32_t rgb) {
    return ((rgb & 0xFFu) << 16) | (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu);
}

static void ui_push_leaf(DirectUiLayout *ul, const DirectUiLeaf *leaf) {
    if (ul->count == ul->cap) {
        uint32_t nc = ul->cap ? ul->cap * 2u : 16u;
        DirectUiLeaf *g = (DirectUiLeaf *)realloc(ul->leaves, (size_t)nc * sizeof(DirectUiLeaf));
        if (!g) return;
        ul->leaves = g; ul->cap = nc;
    }
    ul->leaves[ul->count++] = *leaf;
}

static int32_t find_ui_event_fn(const IrModule *mod, int32_t wid) {
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == wid) return (int32_t)fi;
    }
    return -1;
}

static int32_t ui_layout_node(
    const IrModule *mod,
    DirectUiLayout *ul,
    const CziNode *n,
    int32_t x,
    int32_t y,
    int32_t avail_w
) {
    const CziProp *p;
    int32_t pad = 0, gap = 8, fsize = 14;
    if ((p = czi_find_prop(n->props, n->prop_count, "padding")) && p->kind == CZI_VAL_INT) pad = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "gap")) && p->kind == CZI_VAL_INT) gap = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "size")) && p->kind == CZI_VAL_INT) fsize = (int32_t)p->int_val;

    if (str_eq_cstr(n->kind, "column")) {
        int32_t cy = y + pad;
        int32_t inner_w = avail_w - pad * 2;
        if (inner_w < 40) inner_w = 40;
        for (size_t i = 0; i < n->child_count; i++) {
            cy += ui_layout_node(mod, ul, n->children[i], x + pad, cy, inner_w);
            if (i + 1u < n->child_count) cy += gap;
        }
        return (cy - y) + pad;
    }
    if (str_eq_cstr(n->kind, "row")) {
        int32_t nch = (int32_t)n->child_count;
        if (nch == 0) return 0;
        int32_t inner_w = avail_w - pad * 2 - gap * (nch - 1);
        int32_t cw = inner_w / nch;
        if (cw < 40) cw = 40;
        int32_t cx = x + pad;
        int32_t max_h = 0;
        for (size_t i = 0; i < n->child_count; i++) {
            int32_t ch = ui_layout_node(mod, ul, n->children[i], cx, y + pad, cw);
            if (ch > max_h) max_h = ch;
            cx += cw + gap;
        }
        return max_h + pad * 2;
    }

    DirectUiLeaf lf;
    memset(&lf, 0, sizeof(lf));
    if (str_eq_cstr(n->kind, "button"))        lf.kind = 4;
    else if (str_eq_cstr(n->kind, "input"))    lf.kind = 5;
    else if (str_eq_cstr(n->kind, "checkbox")) lf.kind = 6;
    else if (str_eq_cstr(n->kind, "progress")) lf.kind = 7;
    else if (str_eq_cstr(n->kind, "slider"))   lf.kind = 8;
    else if (str_eq_cstr(n->kind, "textarea")) lf.kind = 9;
    else if (str_eq_cstr(n->kind, "tab"))      lf.kind = 10;
    else if (str_eq_cstr(n->kind, "list"))     lf.kind = 11;
    else if (str_eq_cstr(n->kind, "table"))    lf.kind = 12;
    else                                       lf.kind = 3;

    lf.widget_id = n->widget_id;
    lf.x = x; lf.y = y; lf.w = avail_w;
    lf.h = (lf.kind == 3) ? (fsize + 10) : (lf.kind == 4 || lf.kind == 5) ? 32 : (lf.kind == 7) ? 22 : (lf.kind == 8 || lf.kind == 10) ? 28 : (lf.kind == 9) ? 68 : (lf.kind == 11) ? 64 : (lf.kind == 12) ? 108 : 24;
    if (lf.h < 22) lf.h = 22;
    lf.rgb = ul->dark ? 0xF8FAFCu : 0x0F172Au;
    lf.colorref = rgb_to_cref(lf.rgb);
    if ((p = czi_find_prop(n->props, n->prop_count, "color")) && p->kind == CZI_VAL_COLOR) {
        lf.rgb = p->color_rgba & 0xFFFFFFu;
        lf.colorref = rgb_to_cref(lf.rgb);
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "checked")) && p->kind == CZI_VAL_BOOL && p->bool_val) {
        lf.flags = 1;
    } else if ((lf.kind == 7 || lf.kind == 8 || lf.kind == 10 || lf.kind == 11 || lf.kind == 12) && (p = czi_find_prop(n->props, n->prop_count, "value")) && p->kind == CZI_VAL_INT) {
        int32_t v = (int32_t)p->int_val;
        lf.flags = (lf.kind == 7 || lf.kind == 8) ? (v < 0 ? 0 : (v > 100 ? 100 : v)) : (v < 0 ? 0 : v);
    } else if (lf.kind == 7 || lf.kind == 8) {
        lf.flags = 50;
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "text")) && p->kind == CZI_VAL_STRING) {
        size_t tl = p->str_val.len < (CZ_UI_TEXT_CAP - 1u) ? p->str_val.len : (CZ_UI_TEXT_CAP - 1u);
        memcpy(lf.text, p->str_val.data, tl);
        lf.text[tl] = '\0';
    }
    if (lf.widget_id >= 0) lf.event_fn_idx = find_ui_event_fn(mod, lf.widget_id);
    else                   lf.event_fn_idx = -1;
    ui_push_leaf(ul, &lf);
    return lf.h;
}

bool build_direct_ui_layout(const IrModule *mod, DirectUiLayout *ul) {
    memset(ul, 0, sizeof(*ul));
    ul->width = 400; ul->height = 260; ul->dark = 1; ul->load_fn_idx = -1; ul->timer_fn_idx = -1; ul->tick_ms = 250;
    if (!mod->ui_doc) return false;
    const CziDecl *win = NULL;
    for (size_t i = 0; i < mod->ui_doc->decl_count; i++) {
        if (!mod->ui_doc->decls[i]->is_component) { win = mod->ui_doc->decls[i]; break; }
    }
    if (!win) return false;
    const CziProp *p;
    StrView title = ((p = czi_find_prop(win->props, win->prop_count, "title")) && p->kind == CZI_VAL_STRING)
        ? p->str_val : win->name;
    size_t tl = title.len < sizeof(ul->title) - 1u ? title.len : sizeof(ul->title) - 1u;
    memcpy(ul->title, title.data, tl); ul->title[tl] = '\0';
    if ((p = czi_find_prop(win->props, win->prop_count, "width")) && p->kind == CZI_VAL_INT) ul->width = (int32_t)p->int_val;
    if ((p = czi_find_prop(win->props, win->prop_count, "height")) && p->kind == CZI_VAL_INT) ul->height = (int32_t)p->int_val;
    if ((p = czi_find_prop(win->props, win->prop_count, "theme")) && str_eq_cstr(p->str_val, "light")) ul->dark = 0;
    if ((p = czi_find_prop(win->props, win->prop_count, "tick")) && p->kind == CZI_VAL_INT && p->int_val >= 16) ul->tick_ms = (int32_t)p->int_val;
    {
        unsigned int wf = CZ_WF_DEFAULT;
        if ((p = czi_find_prop(win->props, win->prop_count, "style")) && (p->kind == CZI_VAL_STRING || p->kind == CZI_VAL_IDENT)) {
            wf = cz_win_flags_from_style(cz_win_style_from_str(p->str_val.data, p->str_val.len));
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "resize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_RESIZE; else wf &= ~CZ_WF_RESIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "minimize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_MINIMIZE; else wf &= ~CZ_WF_MINIMIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "maximize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_MAXIMIZE; else wf &= ~CZ_WF_MAXIMIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "close")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_CLOSE; else wf &= ~CZ_WF_CLOSE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "topmost")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_TOPMOST; else wf &= ~CZ_WF_TOPMOST;
        }
        ul->win_flags = wf;
    }
    ul->load_fn_idx = find_ui_event_fn(mod, -1);
    ul->timer_fn_idx = find_ui_event_fn(mod, -2);

    int32_t cy = 0;
    int32_t client_w = ul->width - 16;
    if (client_w < 120) client_w = 120;
    for (size_t c = 0; c < win->child_count; c++) {
        cy += ui_layout_node(mod, ul, win->children[c], 0, cy, client_w);
    }
    return true;
}

