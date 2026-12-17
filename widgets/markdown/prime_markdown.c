/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_markdown.h"

#include <stdlib.h>
#include <string.h>

#include "prime_md.h"
#include "prime_utf8.h"

/* Colors for the dark Notepad theme. */
#define C_HEADING 0xf0f6fc
#define C_H3 0x79c0ff
#define C_H4 0x9fb3c8
#define C_STRONG 0xffffff
#define C_EM 0xd2a8ff
#define C_CODE 0xffa657
#define C_CODE_BG 0x1e2430
#define C_CODE_TEXT 0xe6edf3
#define C_LINK 0x58a6ff
#define C_DEL 0x8b949e
#define C_IMAGE 0x56d4dd
#define C_RULE 0x3d444d
#define C_QUOTE 0x9da7b3
#define C_HEAD_BG 0x1e2430
#define C_CHECKED 0x3fb950

typedef struct {
    prime_markdown_fonts_t fonts;
    char *src;
    size_t len, cap;
    prime_md_doc_t doc;
    int32_t width; /* content width the blocks were built for, -1: none */
    uint32_t rebuilt;
    bool has_table;
    bool relayout_pending;
} md_t;

typedef struct {
    const prime_md_doc_t *doc;
    const lv_font_t *regular, *bold, *h1, *h2, *code;
    int32_t u;   /* screen pixels per Unifont pixel */
    int32_t gap; /* space between blocks */
    lv_color_t page_bg;
    char *tmp;
    size_t tmp_cap;
} ctx_t;

static md_t *get(lv_obj_t *obj)
{
    return lv_obj_get_user_data(obj);
}

/* ------------------------------------------------------------- helpers --- */

/* NUL-terminated copy of s[0..n) in the context's scratch buffer. */
static const char *cstr(ctx_t *c, const char *s, size_t n)
{
    if (n + 1 > c->tmp_cap) {
        size_t cap = c->tmp_cap ? c->tmp_cap : 256;
        while (cap < n + 1)
            cap *= 2;
        char *t = realloc(c->tmp, cap);
        if (!t)
            return "";
        c->tmp = t;
        c->tmp_cap = cap;
    }
    memcpy(c->tmp, s, n);
    c->tmp[n] = '\0';
    return c->tmp;
}

/* Widest line of s[0..n) in pixels. */
static int32_t text_width(const char *s, size_t n, const lv_font_t *f)
{
    int32_t w = 0, best = 0;
    size_t i = 0;
    while (i < n) {
        uint32_t cp;
        i += prime_utf8_decode(s + i, n - i, &cp);
        if (cp == '\n') {
            best = LV_MAX(best, w);
            w = 0;
        } else {
            w += lv_font_get_glyph_width(f, cp, 0);
        }
    }
    return LV_MAX(best, w);
}

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow, int32_t gap)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, 0);
    lv_obj_set_style_pad_column(o, gap, 0);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    return l;
}

static const lv_font_t *bolder(const ctx_t *c, const lv_font_t *f)
{
    if (f == c->regular)
        return c->bold;
    if (f == c->h2)
        return c->h1;
    return f;
}

/* Code spans in body text use the code font; strong runs the bold one. */
static const lv_font_t *run_font(const ctx_t *c, const lv_font_t *base, uint32_t style)
{
    if ((style & PRIME_MD_S_CODE) && base == c->regular)
        return c->code;
    if (style & PRIME_MD_S_STRONG)
        return bolder(c, base);
    return base;
}

/* Spangroup with one span per run of a text block. */
static lv_obj_t *spans(ctx_t *c, lv_obj_t *parent, const prime_md_node_t *n, const lv_font_t *base)
{
    const prime_md_doc_t *d = c->doc;
    lv_obj_t *sg = lv_spangroup_create(parent);
    lv_obj_set_size(sg, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(sg, base, 0);

    for (uint32_t i = 0; i < n->nrun; i++) {
        const prime_md_run_t *r = &d->runs[n->run + i];
        lv_span_t *span = lv_spangroup_add_span(sg);
        if (!span)
            break;
        lv_span_set_text(span, cstr(c, d->text + r->text, r->len));
        lv_style_t *st = lv_span_get_style(span);
        uint32_t s = r->style;

        const lv_font_t *f = run_font(c, base, s);
        if (f != base)
            lv_style_set_text_font(st, f);
        int32_t color = -1;
        if (s & (PRIME_MD_S_LINK | PRIME_MD_S_NOTE))
            color = C_LINK;
        else if (s & PRIME_MD_S_CODE)
            color = C_CODE;
        else if (s & PRIME_MD_S_IMAGE)
            color = C_IMAGE;
        else if (s & PRIME_MD_S_DEL)
            color = C_DEL;
        else if (s & PRIME_MD_S_EM)
            color = C_EM; /* Unifont has no italics */
        else if ((s & PRIME_MD_S_STRONG) && base == c->regular)
            color = C_STRONG;
        if (color >= 0)
            lv_style_set_text_color(st, lv_color_hex((uint32_t)color));
        int decor = LV_TEXT_DECOR_NONE;
        if (s & PRIME_MD_S_LINK)
            decor |= LV_TEXT_DECOR_UNDERLINE;
        if (s & PRIME_MD_S_DEL)
            decor |= LV_TEXT_DECOR_STRIKETHROUGH;
        if (decor != LV_TEXT_DECOR_NONE)
            lv_style_set_text_decor(st, (lv_text_decor_t)decor);
    }
    lv_spangroup_refresh(sg);
    return sg;
}

static int32_t runs_width(ctx_t *c, const prime_md_node_t *n, const lv_font_t *base)
{
    const prime_md_doc_t *d = c->doc;
    int32_t w = 0;
    for (uint32_t i = 0; i < n->nrun; i++) {
        const prime_md_run_t *r = &d->runs[n->run + i];
        const lv_font_t *f = run_font(c, base, r->style);
        w += text_width(d->text + r->text, r->len, f);
    }
    return w;
}

/* --------------------------------------------------------------- blocks --- */

static void build(ctx_t *c, lv_obj_t *parent, uint32_t idx, int32_t avail);

static void build_children(ctx_t *c, lv_obj_t *parent, uint32_t idx, int32_t avail)
{
    for (uint32_t i = c->doc->nodes[idx].first_child; i != PRIME_MD_NONE; i = c->doc->nodes[i].next)
        build(c, parent, i, avail);
}

static void build_heading(ctx_t *c, lv_obj_t *parent, const prime_md_node_t *n)
{
    const lv_font_t *f = n->level == 1 ? c->h1 : n->level == 2 ? c->h2 : c->bold;
    uint32_t color = n->level <= 2 ? C_HEADING : n->level == 3 ? C_H3 : C_H4;
    lv_obj_t *sg = spans(c, parent, n, f);
    lv_obj_set_style_text_color(sg, lv_color_hex(color), 0);
    if (n->level <= 2) {
        lv_obj_set_style_border_side(sg, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(sg, c->u, 0);
        lv_obj_set_style_border_color(sg, lv_color_hex(C_RULE), 0);
        lv_obj_set_style_pad_bottom(sg, 2 * c->u, 0);
    }
    lv_obj_set_style_margin_top(sg, c->gap / 2, 0);
}

static void build_code(ctx_t *c, lv_obj_t *parent, const prime_md_node_t *n)
{
    const prime_md_doc_t *d = c->doc;
    lv_obj_t *b = box(parent, LV_FLEX_FLOW_COLUMN, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_CODE_BG), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 3 * c->u, 0);
    lv_obj_set_style_pad_hor(b, 6 * c->u, 0);
    lv_obj_set_style_pad_ver(b, 4 * c->u, 0);

    /* The runs of a code block are contiguous in doc->text. */
    size_t start = n->nrun ? d->runs[n->run].text : 0, len = 0;
    if (n->nrun) {
        const prime_md_run_t *last = &d->runs[n->run + n->nrun - 1];
        len = last->text + last->len - start;
    }
    lv_obj_t *l = label(b, cstr(c, d->text + start, len), c->code);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(l, lv_color_hex(C_CODE_TEXT), 0);
}

static void build_quote(ctx_t *c, lv_obj_t *parent, uint32_t idx, int32_t avail)
{
    static const struct {
        const char *type, *title;
        uint32_t color;
    } kinds[] = {
        { "note", "Note", 0x4493f8 },           { "tip", "Tip", 0x3fb950 },
        { "important", "Important", 0xab7df8 }, { "warning", "Warning", 0xd29922 },
        { "caution", "Caution", 0xf85149 },
    };
    const prime_md_node_t *n = &c->doc->nodes[idx];
    uint32_t color = C_RULE;
    const char *title = NULL;

    lv_obj_t *q = box(parent, LV_FLEX_FLOW_COLUMN, c->gap / 2);
    if (n->kind == PRIME_MD_ADMONITION) {
        title = cstr(c, c->doc->text + n->info, n->info_len);
        color = C_LINK;
        for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
            if (strcmp(title, kinds[i].type) == 0) {
                title = kinds[i].title;
                color = kinds[i].color;
                break;
            }
        }
    }
    int32_t bw = 3 * c->u, pad = 6 * c->u;
    lv_obj_set_style_border_side(q, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(q, bw, 0);
    lv_obj_set_style_border_color(q, lv_color_hex(color), 0);
    lv_obj_set_style_pad_left(q, pad, 0);
    lv_obj_set_style_text_color(q, lv_color_hex(C_QUOTE), 0);
    if (title) {
        lv_obj_t *t = label(q, title, c->bold);
        lv_obj_set_style_text_color(t, lv_color_hex(color), 0);
    }
    build_children(c, q, idx, avail - bw - pad);
}

static void list_marker(const prime_md_node_t *list, const prime_md_node_t *li, char *buf, size_t size)
{
    static const char *const bullets[] = { "\xe2\x80\xa2", "\xe2\x97\xa6", "\xe2\x96\xaa" }; /* • ◦ ▪ */
    const char *box = (li->flags & PRIME_MD_F_CHECKED) ? "\xe2\x98\x91" : "\xe2\x98\x90"; /* ☑ ☐ */
    bool task = li->flags & PRIME_MD_F_TASK;

    if (list->kind == PRIME_MD_OL)
        lv_snprintf(buf, size, task ? "%u. %s" : "%u.", (unsigned)li->number, box);
    else
        lv_snprintf(buf, size, "%s", task ? box : bullets[list->level % 3]);
}

static void build_list(ctx_t *c, lv_obj_t *parent, uint32_t idx, int32_t avail)
{
    const prime_md_doc_t *d = c->doc;
    const prime_md_node_t *n = &d->nodes[idx];
    bool tight = n->flags & PRIME_MD_F_TIGHT;
    char mk[32];
    int32_t mw = 0, mgap = 4 * c->u;

    for (uint32_t i = n->first_child; i != PRIME_MD_NONE; i = d->nodes[i].next) {
        list_marker(n, &d->nodes[i], mk, sizeof(mk));
        mw = LV_MAX(mw, text_width(mk, strlen(mk), c->regular));
    }
    lv_obj_t *l = box(parent, LV_FLEX_FLOW_COLUMN, tight ? 2 * c->u : c->gap / 2);
    for (uint32_t i = n->first_child; i != PRIME_MD_NONE; i = d->nodes[i].next) {
        const prime_md_node_t *li = &d->nodes[i];
        lv_obj_t *row = box(l, LV_FLEX_FLOW_ROW, mgap);
        list_marker(n, li, mk, sizeof(mk));
        lv_obj_t *m = label(row, mk, c->regular);
        lv_obj_set_width(m, mw);
        if (n->kind == PRIME_MD_OL)
            lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_RIGHT, 0);
        if (li->flags & PRIME_MD_F_CHECKED)
            lv_obj_set_style_text_color(m, lv_color_hex(C_CHECKED), 0);
        lv_obj_t *body = box(row, LV_FLEX_FLOW_COLUMN, c->gap / 2);
        lv_obj_set_flex_grow(body, 1);
        if (li->kind == PRIME_MD_LI)
            build_children(c, body, i, avail - mw - mgap);
        else
            build(c, body, i, avail - mw - mgap);
    }
}

static void build_footnotes(ctx_t *c, lv_obj_t *parent, uint32_t idx, int32_t avail)
{
    const prime_md_doc_t *d = c->doc;
    char mk[16];
    lv_obj_t *f = box(parent, LV_FLEX_FLOW_COLUMN, c->gap / 2);
    lv_obj_set_style_border_side(f, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(f, c->u, 0);
    lv_obj_set_style_border_color(f, lv_color_hex(C_RULE), 0);
    lv_obj_set_style_pad_top(f, c->gap / 2, 0);
    lv_obj_set_style_text_color(f, lv_color_hex(C_QUOTE), 0);
    for (uint32_t i = d->nodes[idx].first_child; i != PRIME_MD_NONE; i = d->nodes[i].next) {
        const prime_md_node_t *fn = &d->nodes[i];
        if (fn->kind != PRIME_MD_FOOTNOTE) {
            build(c, f, i, avail);
            continue;
        }
        lv_obj_t *row = box(f, LV_FLEX_FLOW_ROW, 4 * c->u);
        lv_snprintf(mk, sizeof(mk), "[%u]", (unsigned)fn->number);
        lv_obj_t *m = label(row, mk, c->regular);
        lv_obj_set_style_text_color(m, lv_color_hex(C_LINK), 0);
        int32_t mw = text_width(mk, strlen(mk), c->regular);
        lv_obj_t *body = box(row, LV_FLEX_FLOW_COLUMN, c->gap / 2);
        lv_obj_set_flex_grow(body, 1);
        build_children(c, body, i, avail - mw - 4 * c->u);
    }
}

static void table_delete_cb(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

/*
 * Fit the columns into `budget` pixels: columns narrower than an equal
 * share keep their natural width, the others split what is left.
 */
static void fit_columns(int32_t *w, uint32_t ncol, int32_t budget, int32_t minw)
{
    int64_t total = 0;
    for (uint32_t i = 0; i < ncol; i++)
        total += w[i];
    if (total <= budget)
        return;

    bool fixed[64] = { false };
    int32_t remaining = budget;
    uint32_t left = ncol;
    bool changed = true;
    while (changed && left) {
        changed = false;
        int32_t share = remaining / (int32_t)left;
        for (uint32_t i = 0; i < ncol; i++) {
            if (!fixed[i] && w[i] <= share) {
                fixed[i] = true;
                remaining -= w[i];
                left--;
                changed = true;
            }
        }
    }
    for (uint32_t i = 0; i < ncol && left; i++) {
        if (fixed[i])
            continue;
        int32_t share = remaining / (int32_t)left;
        w[i] = LV_MAX(share, minw);
        remaining -= share;
        left--;
    }
}

#define MAX_COLUMNS 64

static void build_table(ctx_t *c, lv_obj_t *parent, uint32_t idx, int32_t avail)
{
    const prime_md_doc_t *d = c->doc;
    const prime_md_node_t *t = &d->nodes[idx];
    uint32_t nrow = 0, ncol = t->number;
    int32_t colw[MAX_COLUMNS];
    int32_t line = c->u, padh = 4 * c->u, padv = c->u;

    for (uint32_t r = t->first_child; r != PRIME_MD_NONE; r = d->nodes[r].next) {
        uint32_t k = 0;
        for (uint32_t x = d->nodes[r].first_child; x != PRIME_MD_NONE; x = d->nodes[x].next)
            k++;
        ncol = LV_MAX(ncol, k);
        nrow++;
    }
    ncol = LV_MIN(ncol, MAX_COLUMNS);
    lv_obj_t *tab = lv_obj_create(parent);
    lv_obj_remove_style_all(tab);
    lv_obj_set_size(tab, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(tab, false);
    lv_obj_set_clickable(tab, false);
    if (!nrow || !ncol)
        return;

    /* Natural column widths, then fitted to the available width. */
    for (uint32_t i = 0; i < ncol; i++)
        colw[i] = 2 * padh + 3 * lv_font_get_glyph_width(c->regular, 'M', 0);
    for (uint32_t r = t->first_child; r != PRIME_MD_NONE; r = d->nodes[r].next) {
        uint32_t k = 0;
        for (uint32_t x = d->nodes[r].first_child; x != PRIME_MD_NONE && k < ncol;
             x = d->nodes[x].next, k++) {
            const prime_md_node_t *cell = &d->nodes[x];
            const lv_font_t *f = (cell->flags & PRIME_MD_F_HEADER) ? c->bold : c->regular;
            colw[k] = LV_MAX(colw[k], runs_width(c, cell, f) + 2 * padh + 1);
        }
    }
    int32_t minw = 2 * padh + 4 * lv_font_get_glyph_width(c->regular, 'M', 0);
    fit_columns(colw, ncol, avail - (int32_t)(ncol + 1) * line, minw);

    int32_t *dsc = lv_malloc(sizeof(int32_t) * (ncol + 1 + nrow + 1));
    if (!dsc)
        return;
    for (uint32_t i = 0; i < ncol; i++)
        dsc[i] = colw[i];
    dsc[ncol] = LV_GRID_TEMPLATE_LAST;
    for (uint32_t i = 0; i < nrow; i++)
        dsc[ncol + 1 + i] = LV_GRID_CONTENT;
    dsc[ncol + 1 + nrow] = LV_GRID_TEMPLATE_LAST;
    lv_obj_add_event_cb(tab, table_delete_cb, LV_EVENT_DELETE, dsc);

    /* The table background shows through 1-pixel gaps as grid lines. */
    lv_obj_set_style_bg_color(tab, lv_color_hex(C_RULE), 0);
    lv_obj_set_style_bg_opa(tab, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(tab, line, 0);
    lv_obj_set_style_pad_row(tab, line, 0);
    lv_obj_set_style_pad_column(tab, line, 0);
    lv_obj_set_grid_dsc_array(tab, dsc, dsc + ncol + 1);

    /*
     * Every cell of a row gets the height of the tallest one, computed from
     * the wrapped text (LV_GRID_ALIGN_STRETCH sizes rows by the items'
     * content height and loses their padding).
     */
    lv_obj_t *cells[MAX_COLUMNS];
    uint32_t row = 0;
    for (uint32_t r = t->first_child; r != PRIME_MD_NONE; r = d->nodes[r].next, row++) {
        bool head = d->nodes[r].flags & PRIME_MD_F_HEADER;
        lv_color_t bg = head ? lv_color_hex(C_HEAD_BG) : c->page_bg;
        int32_t row_h = 0;
        uint32_t k = 0;
        for (uint32_t x = d->nodes[r].first_child; x != PRIME_MD_NONE && k < ncol;
             x = d->nodes[x].next, k++) {
            const prime_md_node_t *cell = &d->nodes[x];
            lv_obj_t *sg = spans(c, tab, cell, (cell->flags & PRIME_MD_F_HEADER) ? c->bold : c->regular);
            lv_obj_set_width(sg, colw[k]);
            lv_obj_set_style_pad_hor(sg, padh, 0);
            lv_obj_set_style_pad_ver(sg, padv, 0);
            lv_obj_set_style_bg_color(sg, bg, 0);
            lv_obj_set_style_bg_opa(sg, LV_OPA_COVER, 0);
            lv_text_align_t al = cell->align == PRIME_MD_ALIGN_CENTER  ? LV_TEXT_ALIGN_CENTER
                                 : cell->align == PRIME_MD_ALIGN_RIGHT ? LV_TEXT_ALIGN_RIGHT
                                                                       : LV_TEXT_ALIGN_LEFT;
            lv_obj_set_style_text_align(sg, al, 0);
            int32_t h = cell->nrun ? lv_spangroup_get_expand_height(sg, colw[k] - 2 * padh) : 0;
            row_h = LV_MAX(row_h, h);
            cells[k] = sg;
        }
        /* Rows with fewer cells: fill the rest so the grid lines stay even. */
        for (; k < ncol; k++) {
            lv_obj_t *e = lv_obj_create(tab);
            lv_obj_remove_style_all(e);
            lv_obj_set_width(e, colw[k]);
            lv_obj_set_style_bg_color(e, bg, 0);
            lv_obj_set_style_bg_opa(e, LV_OPA_COVER, 0);
            cells[k] = e;
        }
        row_h = LV_MAX(row_h, lv_font_get_line_height(c->regular)) + 2 * padv;
        for (k = 0; k < ncol; k++) {
            lv_obj_set_height(cells[k], row_h);
            lv_obj_set_grid_cell(cells[k], LV_GRID_ALIGN_START, (int32_t)k, 1, LV_GRID_ALIGN_START,
                                 (int32_t)row, 1);
        }
    }
}

/* Build exactly one child of `parent` for node idx. */
static void build(ctx_t *c, lv_obj_t *parent, uint32_t idx, int32_t avail)
{
    const prime_md_node_t *n = &c->doc->nodes[idx];
    switch (n->kind) {
    case PRIME_MD_PARA:
    case PRIME_MD_CELL:
        spans(c, parent, n, c->regular);
        break;
    case PRIME_MD_HEADING:
        build_heading(c, parent, n);
        break;
    case PRIME_MD_CODE:
        build_code(c, parent, n);
        break;
    case PRIME_MD_HR: {
        lv_obj_t *hr = box(parent, LV_FLEX_FLOW_COLUMN, 0);
        lv_obj_set_height(hr, 2 * c->u);
        lv_obj_set_style_bg_color(hr, lv_color_hex(C_RULE), 0);
        lv_obj_set_style_bg_opa(hr, LV_OPA_COVER, 0);
        break;
    }
    case PRIME_MD_QUOTE:
    case PRIME_MD_ADMONITION:
        build_quote(c, parent, idx, avail);
        break;
    case PRIME_MD_UL:
    case PRIME_MD_OL:
        build_list(c, parent, idx, avail);
        break;
    case PRIME_MD_TABLE:
        build_table(c, parent, idx, avail);
        break;
    case PRIME_MD_FOOTNOTES:
        build_footnotes(c, parent, idx, avail);
        break;
    default: { /* LI, ROW, FOOTNOTE out of place: their children in a column */
        lv_obj_t *b = box(parent, LV_FLEX_FLOW_COLUMN, c->gap / 2);
        build_children(c, b, idx, avail);
        break;
    }
    }
}

/* -------------------------------------------------------------- update --- */

static void ctx_init(ctx_t *c, lv_obj_t *obj, md_t *md)
{
    const lv_font_t *base = lv_obj_get_style_text_font(obj, LV_PART_MAIN);
    memset(c, 0, sizeof(*c));
    c->doc = &md->doc;
    c->regular = md->fonts.regular ? md->fonts.regular : base;
    c->bold = md->fonts.bold ? md->fonts.bold : c->regular;
    c->h2 = md->fonts.h2 ? md->fonts.h2 : c->bold;
    c->h1 = md->fonts.h1 ? md->fonts.h1 : c->h2;
    c->code = md->fonts.code ? md->fonts.code : c->regular;
    c->u = LV_MAX(1, lv_font_get_line_height(c->regular) / 16);
    c->gap = 8 * c->u;
    c->page_bg = lv_obj_get_style_bg_color(obj, LV_PART_MAIN);
}

static bool doc_has_table(const prime_md_doc_t *d)
{
    for (uint32_t i = 0; i < d->nnode; i++) {
        if (d->nodes[i].kind == PRIME_MD_TABLE)
            return true;
    }
    return false;
}

/*
 * Show `nd` (taking ownership): widgets of unchanged leading and trailing
 * top-level blocks are kept, the ones in between rebuilt. full: rebuild all.
 */
static void show(lv_obj_t *obj, md_t *md, prime_md_doc_t *nd, bool full)
{
    lv_obj_update_layout(obj);
    int32_t width = lv_obj_get_content_width(obj);
    const prime_md_doc_t *old = &md->doc;
    uint32_t oldn = prime_md_block_count(old), newn = prime_md_block_count(nd);
    uint32_t pre = 0, suf = 0;
    uint32_t first = newn ? nd->nodes[0].first_child : PRIME_MD_NONE;

    if (full || width != md->width || lv_obj_get_child_count(obj) != oldn) {
        lv_obj_clean(obj);
    } else {
        uint32_t a = oldn ? old->nodes[0].first_child : PRIME_MD_NONE;
        while (a != PRIME_MD_NONE && first != PRIME_MD_NONE && prime_md_equal(old, a, nd, first)) {
            a = old->nodes[a].next;
            first = nd->nodes[first].next;
            pre++;
        }

        /* Align the remaining blocks at the end. Only the final run of
         * equal blocks can keep its widgets. */
        uint32_t b = first;
        for (uint32_t i = newn; i < oldn; i++)
            a = old->nodes[a].next;
        for (uint32_t i = oldn; i < newn; i++)
            b = nd->nodes[b].next;
        while (a != PRIME_MD_NONE && b != PRIME_MD_NONE) {
            suf = prime_md_equal(old, a, nd, b) ? suf + 1 : 0;
            a = old->nodes[a].next;
            b = nd->nodes[b].next;
        }
        for (uint32_t i = oldn - suf; i-- > pre;)
            lv_obj_delete(lv_obj_get_child(obj, (int32_t)i));
    }
    prime_md_free(&md->doc);
    md->doc = *nd;
    memset(nd, 0, sizeof(*nd));

    ctx_t c;
    ctx_init(&c, obj, md);
    lv_obj_set_style_pad_row(obj, c.gap, 0);
    lv_obj_set_style_text_line_space(obj, 2 * c.u, 0);
    for (uint32_t i = pre; i < newn - suf; i++) {
        build(&c, obj, first, width);
        lv_obj_move_to_index(lv_obj_get_child(obj, -1), (int32_t)i);
        first = md->doc.nodes[first].next;
    }
    free(c.tmp);
    md->rebuilt = newn - suf - pre;
    md->width = width;
    md->has_table = doc_has_table(&md->doc);
}

static prime_status_t reparse(lv_obj_t *obj, md_t *md)
{
    prime_md_doc_t nd;
    prime_status_t st = prime_md_parse(&nd, md->src, md->len);
    if (st != PRIME_OK)
        return st;
    show(obj, md, &nd, false);
    return PRIME_OK;
}

/* Tables are laid out for the width at build time. */
static void relayout_cb(void *user)
{
    lv_obj_t *obj = user;
    md_t *md = get(obj);
    md->relayout_pending = false;
    prime_md_doc_t nd = md->doc;
    memset(&md->doc, 0, sizeof(md->doc));
    show(obj, md, &nd, true);
}

static void event_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    md_t *md = get(obj);
    if (!md)
        return;
    if (lv_event_get_code(e) == LV_EVENT_SIZE_CHANGED) {
        if (md->has_table && !md->relayout_pending &&
            lv_obj_get_content_width(obj) != md->width) {
            md->relayout_pending = lv_async_call(relayout_cb, obj) == LV_RESULT_OK;
        }
    } else if (lv_event_get_code(e) == LV_EVENT_DELETE) {
        if (md->relayout_pending)
            lv_async_call_cancel(relayout_cb, obj);
        prime_md_free(&md->doc);
        free(md->src);
        lv_free(md);
        lv_obj_set_user_data(obj, NULL);
    }
}

/* ------------------------------------------------------------------ API --- */

lv_obj_t *prime_markdown_create(lv_obj_t *parent)
{
    md_t *md = lv_malloc_zeroed(sizeof(*md));
    if (!md)
        return NULL;
    md->width = -1;
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_user_data(obj, md);
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(obj, LV_DIR_VER);
    lv_obj_add_event_cb(obj, event_cb, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_add_event_cb(obj, event_cb, LV_EVENT_DELETE, NULL);
    return obj;
}

void prime_markdown_set_fonts(lv_obj_t *obj, const prime_markdown_fonts_t *fonts)
{
    md_t *md = get(obj);
    if (!md)
        return;
    if (fonts)
        md->fonts = *fonts;
    else
        memset(&md->fonts, 0, sizeof(md->fonts));
    prime_md_doc_t nd = md->doc;
    memset(&md->doc, 0, sizeof(md->doc));
    show(obj, md, &nd, true);
}

static bool reserve(md_t *md, size_t need)
{
    if (need <= md->cap)
        return true;
    size_t cap = md->cap ? md->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2)
            return false;
        cap *= 2;
    }
    char *p = realloc(md->src, cap);
    if (!p)
        return false;
    md->src = p;
    md->cap = cap;
    return true;
}

prime_status_t prime_markdown_set_text(lv_obj_t *obj, const char *text, size_t len)
{
    md_t *md = get(obj);
    if (!md)
        return PRIME_E_INVALID;
    char *old = md->src;
    size_t old_len = md->len, old_cap = md->cap;
    md->src = NULL;
    md->len = md->cap = 0;
    if (!reserve(md, len + 1)) {
        md->src = old;
        md->len = old_len;
        md->cap = old_cap;
        return PRIME_E_NOMEM;
    }
    if (len)
        memcpy(md->src, text, len);
    md->len = len;
    prime_status_t st = reparse(obj, md);
    if (st != PRIME_OK) {
        free(md->src);
        md->src = old;
        md->len = old_len;
        md->cap = old_cap;
        return st;
    }
    free(old);
    return PRIME_OK;
}

prime_status_t prime_markdown_append_text(lv_obj_t *obj, const char *text, size_t len)
{
    md_t *md = get(obj);
    if (!md)
        return PRIME_E_INVALID;
    if (len > SIZE_MAX - md->len - 1 || !reserve(md, md->len + len + 1))
        return PRIME_E_NOMEM;
    size_t old_len = md->len;
    if (len)
        memcpy(md->src + md->len, text, len);
    md->len += len;
    prime_status_t st = reparse(obj, md);
    if (st != PRIME_OK)
        md->len = old_len;
    return st;
}

void prime_markdown_clear(lv_obj_t *obj)
{
    md_t *md = get(obj);
    if (!md)
        return;
    md->len = 0;
    prime_md_free(&md->doc);
    lv_obj_clean(obj);
    md->rebuilt = 0;
    md->has_table = false;
}

uint32_t prime_markdown_block_count(lv_obj_t *obj)
{
    md_t *md = get(obj);
    return md ? prime_md_block_count(&md->doc) : 0;
}

uint32_t prime_markdown_rebuilt_count(lv_obj_t *obj)
{
    md_t *md = get(obj);
    return md ? md->rebuilt : 0;
}

void prime_markdown_scroll_to_source(lv_obj_t *obj, size_t offset)
{
    md_t *md = get(obj);
    if (!md || !md->doc.nnode)
        return;
    const prime_md_doc_t *d = &md->doc;
    int32_t best = 0, k = 0;
    uint32_t best_source = 0;
    for (uint32_t i = d->nodes[0].first_child; i != PRIME_MD_NONE; i = d->nodes[i].next, k++) {
        uint32_t source = d->nodes[i].src;
        if (source != PRIME_MD_NONE && source <= offset && source >= best_source) {
            best = k;
            best_source = source;
        }
    }
    lv_obj_update_layout(obj);
    lv_obj_t *child = lv_obj_get_child(obj, best);
    if (!child)
        return;
    lv_area_t a, b;
    lv_obj_get_coords(child, &a);
    lv_obj_get_coords(obj, &b);
    int32_t top = b.y1 + lv_obj_get_style_pad_top(obj, LV_PART_MAIN) +
                  lv_obj_get_style_border_width(obj, LV_PART_MAIN);
    lv_obj_scroll_by_bounded(obj, 0, top - a.y1, LV_ANIM_OFF);
}

bool prime_markdown_handle_key(lv_obj_t *obj, const prime_key_event_t *ev)
{
    md_t *md = get(obj);
    if (!md)
        return false;
    const lv_font_t *f = md->fonts.regular ? md->fonts.regular : lv_obj_get_style_text_font(obj, 0);
    int32_t line = lv_font_get_line_height(f) + lv_obj_get_style_text_line_space(obj, 0);
    int32_t page = LV_MAX(line, lv_obj_get_content_height(obj) - line);
    bool shift = ev->mods & PRIME_MOD_SHIFT;
    int32_t dy;

    switch (ev->key) {
    case PRIME_KEY_UP: dy = line; break;
    case PRIME_KEY_DOWN: dy = -line; break;
    case PRIME_KEY_PAGE_UP: dy = page; break;
    case PRIME_KEY_PAGE_DOWN: dy = -page; break;
    case PRIME_KEY_SPACE: dy = shift ? page : -page; break;
    case PRIME_KEY_HOME: dy = lv_obj_get_scroll_top(obj); break;
    case PRIME_KEY_END: dy = -lv_obj_get_scroll_bottom(obj); break;
    case PRIME_KEY_CHAR:
        if (ev->code != ' ' || (ev->mods & (PRIME_MOD_CTRL | PRIME_MOD_ALT)))
            return false;
        dy = shift ? page : -page;
        break;
    default:
        return false;
    }
    lv_obj_scroll_by_bounded(obj, 0, dy, LV_ANIM_OFF);
    return true;
}
