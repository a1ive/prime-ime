/* SPDX-License-Identifier: MPL-2.0 */
/* PRIME text editor widget: see prime_textedit.h. */
#include <stdlib.h>
#include <string.h>

#include "prime_textedit.h"
#include "prime_utf8.h"

#define PREEDIT_MAX_SEGS PRIME_MAX_SEGMENTS
#define BLINK_MS 530

typedef enum { EDIT_OTHER, EDIT_TYPE, EDIT_BACKSPACE, EDIT_DELETE } edit_kind_t;

typedef struct te {
    lv_obj_t *obj;
    prime_textbuf_t tb;
    size_t cursor, anchor;
    int32_t goal_x;      /* preferred x for Up / Down, -1 = none */
    size_t top_line;
    int32_t scroll_x;
    bool single_line, line_numbers, active, caret_on, dragging;
    unsigned tab_width;
    edit_kind_t last_edit;
    lv_timer_t *blink;
    void (*before_click)(lv_obj_t *obj, void *user);
    void *before_click_user;

    char *pre;           /* preedit */
    size_t pre_len, pre_cap;
    prime_segment_t segs[PREEDIT_MAX_SEGS];
    uint32_t nseg, pre_caret;

    char *line;          /* scratch: one display line */
    size_t line_cap;
} te_t;

/* Shared by all editors (one user, one clipboard). */
static char *g_clip;
static size_t g_clip_len;

static te_t *get(lv_obj_t *obj)
{
    return lv_obj_get_user_data(obj);
}

/* ---------------------------------------------------------------- metrics */

static const lv_font_t *font_of(const te_t *te)
{
    return lv_obj_get_style_text_font(te->obj, LV_PART_MAIN);
}

static int32_t line_h(const te_t *te)
{
    int32_t h = lv_font_get_line_height(font_of(te));
    return h > 0 ? h : 16;
}

static int32_t space_w(const te_t *te)
{
    int32_t w = lv_font_get_glyph_width(font_of(te), ' ', 0);
    return w > 0 ? w : 8;
}

static unsigned digits(size_t n)
{
    unsigned d = 1;
    while (n >= 10) {
        n /= 10;
        d++;
    }
    return d;
}

static int32_t gutter_w(const te_t *te)
{
    if (!te->line_numbers || te->single_line)
        return 0;
    unsigned d = digits(prime_textbuf_line_count(&te->tb));
    if (d < 3)
        d = 3;
    return (int32_t)(d + 2) * lv_font_get_glyph_width(font_of(te), '0', 0);
}

/* Area where text is drawn (content area minus the gutter). */
static void text_area(const te_t *te, lv_area_t *a)
{
    lv_obj_get_content_coords(te->obj, a);
    a->x1 += gutter_w(te);
}

static size_t visible_rows(const te_t *te)
{
    lv_area_t a;
    text_area(te, &a);
    int32_t rows = lv_area_get_height(&a) / line_h(te);
    return rows > 0 ? (size_t)rows : 1;
}

/* Advance of code point cp at x (tabs go to the next tab stop). */
static int32_t advance(const te_t *te, uint32_t cp, int32_t x)
{
    if (cp == '\t') {
        int32_t tab = space_w(te) * (int32_t)te->tab_width;
        return tab > 0 ? (x / tab + 1) * tab - x : 0;
    }
    return lv_font_get_glyph_width(font_of(te), cp, 0);
}

/* x of byte offset off within s[0, len). */
static int32_t x_of(const te_t *te, const char *s, size_t len, size_t off)
{
    int32_t x = 0;
    size_t pos = 0;
    if (off > len)
        off = len;
    while (pos < off) {
        uint32_t cp;
        pos += prime_utf8_decode(s + pos, len - pos, &cp);
        x += advance(te, cp, x);
    }
    return x;
}

/* Offset in s nearest to x. */
static size_t off_at_x(const te_t *te, const char *s, size_t len, int32_t x)
{
    int32_t cx = 0;
    size_t pos = 0;
    while (pos < len) {
        uint32_t cp;
        size_t n = prime_utf8_decode(s + pos, len - pos, &cp);
        int32_t w = advance(te, cp, cx);
        if (x < cx + w / 2)
            break;
        cx += w;
        pos += n;
    }
    return pos;
}

/* -------------------------------------------------------- display lines */

static bool reserve_line(te_t *te, size_t n)
{
    if (n <= te->line_cap)
        return true;
    size_t cap = te->line_cap ? te->line_cap : 256;
    while (cap < n)
        cap *= 2;
    char *p = realloc(te->line, cap);
    if (!p)
        return false;
    te->line = p;
    te->line_cap = cap;
    return true;
}

/*
 * Copy line into the scratch buffer, with the preedit spliced in at the
 * caret. *pre_at receives the preedit's offset (SIZE_MAX if none) and
 * *line_start the buffer offset of the line.
 */
static size_t display_line(te_t *te, size_t line, size_t *pre_at, size_t *line_start)
{
    size_t s = prime_textbuf_line_start(&te->tb, line);
    size_t e = prime_textbuf_line_end(&te->tb, line);
    bool pre = te->pre_len && prime_textbuf_line_of(&te->tb, te->cursor) == line;
    *pre_at = SIZE_MAX;
    *line_start = s;
    if (!reserve_line(te, e - s + (pre ? te->pre_len : 0) + 1))
        return 0;
    if (!pre) {
        size_t n = prime_textbuf_copy(&te->tb, s, e, te->line);
        te->line[n] = '\0';
        return n;
    }
    size_t c = te->cursor - s;
    prime_textbuf_copy(&te->tb, s, te->cursor, te->line);
    memcpy(te->line + c, te->pre, te->pre_len);
    prime_textbuf_copy(&te->tb, te->cursor, e, te->line + c + te->pre_len);
    size_t n = e - s + te->pre_len;
    te->line[n] = '\0';
    *pre_at = c;
    return n;
}

/* Display offset of buffer position pos on a line (skipping the preedit). */
static size_t disp_off(const te_t *te, size_t pos, size_t line_start, size_t pre_at)
{
    size_t off = pos - line_start;
    return (pre_at != SIZE_MAX && off >= pre_at) ? off + te->pre_len : off;
}

/* Caret x relative to the line start. */
static int32_t caret_x(te_t *te, size_t *line_out)
{
    size_t line = prime_textbuf_line_of(&te->tb, te->cursor), pre_at, ls;
    size_t n = display_line(te, line, &pre_at, &ls);
    size_t off = pre_at != SIZE_MAX ? pre_at + te->pre_caret : te->cursor - ls;
    if (line_out)
        *line_out = line;
    return x_of(te, te->line, n, off);
}

/* --------------------------------------------------------------- state */

static void changed(te_t *te)
{
    te->caret_on = true;
    if (te->blink)
        lv_timer_reset(te->blink);
    lv_obj_invalidate(te->obj);
    lv_obj_send_event(te->obj, LV_EVENT_VALUE_CHANGED, NULL);
}

static void ensure_visible(te_t *te)
{
    size_t line;
    int32_t cx = caret_x(te, &line);
    size_t rows = visible_rows(te);
    if (line < te->top_line)
        te->top_line = line;
    else if (line >= te->top_line + rows)
        te->top_line = line - rows + 1;

    lv_area_t a;
    text_area(te, &a);
    int32_t w = lv_area_get_width(&a);
    int32_t margin = space_w(te) * 4;
    if (margin > w / 3)
        margin = w / 3;
    if (cx < te->scroll_x + (te->scroll_x ? margin : 0))
        te->scroll_x = cx - margin > 0 ? cx - margin : 0;
    else if (cx > te->scroll_x + w - margin)
        te->scroll_x = cx - w + margin;
}

static bool has_sel(const te_t *te)
{
    return te->cursor != te->anchor;
}

static void sel_range(const te_t *te, size_t *s, size_t *e)
{
    *s = te->cursor < te->anchor ? te->cursor : te->anchor;
    *e = te->cursor < te->anchor ? te->anchor : te->cursor;
}

static void move_to(te_t *te, size_t pos, bool extend)
{
    size_t len = prime_textbuf_length(&te->tb);
    te->cursor = pos > len ? len : pos;
    if (!extend)
        te->anchor = te->cursor;
    te->last_edit = EDIT_OTHER;
    prime_textbuf_break(&te->tb);
    ensure_visible(te);
    changed(te);
}

/* Start an edit of the given kind; consecutive edits of one kind merge. */
static void begin_edit(te_t *te, edit_kind_t kind)
{
    if (kind != te->last_edit || kind == EDIT_OTHER)
        prime_textbuf_break(&te->tb);
    te->last_edit = kind;
}

static bool delete_sel(te_t *te)
{
    size_t s, e;
    sel_range(te, &s, &e);
    if (!prime_textbuf_delete(&te->tb, s, e))
        return false;
    te->cursor = te->anchor = s;
    return true;
}

static bool insert_text(te_t *te, const char *text, size_t len, edit_kind_t kind)
{
    char *tmp = NULL;
    if (te->single_line && memchr(text, '\n', len)) {
        tmp = malloc(len);
        if (!tmp)
            return false;
        for (size_t i = 0; i < len; i++)
            tmp[i] = text[i] == '\n' || text[i] == '\r' ? ' ' : text[i];
        text = tmp;
    }
    if (has_sel(te))
        kind = EDIT_OTHER;
    begin_edit(te, kind);
    bool ok = (!has_sel(te) || delete_sel(te)) &&
              prime_textbuf_insert(&te->tb, te->cursor, text, len);
    if (ok)
        te->cursor = te->anchor = te->cursor + len;
    if (kind == EDIT_OTHER)
        prime_textbuf_break(&te->tb);
    free(tmp);
    te->goal_x = -1;
    ensure_visible(te);
    changed(te);
    return ok;
}

/* ------------------------------------------------------------- drawing */

static void fill(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                 lv_color_t color, lv_opa_t opa)
{
    if (x2 < x1 || y2 < y1)
        return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = color;
    d.bg_opa = opa;
    d.border_width = 0;
    d.radius = 0;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(layer, &d, &a);
}

static void text_run(te_t *te, lv_layer_t *layer, const char *s, size_t n, int32_t x,
                     int32_t y, lv_color_t color)
{
    if (!n)
        return;
    char *copy = malloc(n + 1);
    if (!copy)
        return;
    memcpy(copy, s, n);
    copy[n] = '\0';
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = copy;
    d.text_local = 1;
    d.font = font_of(te);
    d.color = color;
    d.flag = LV_TEXT_FLAG_EXPAND;
    lv_area_t a = { x, y, x + 0x3fffff, y + line_h(te) - 1 };
    lv_draw_label(layer, &d, &a);
    free(copy);
}

static void draw_line(te_t *te, lv_layer_t *layer, size_t line, int32_t x0, int32_t y,
                      const lv_area_t *ta)
{
    const int32_t lh = line_h(te);
    lv_color_t fg = lv_obj_get_style_text_color(te->obj, LV_PART_MAIN);
    size_t pre_at, ls;
    size_t n = display_line(te, line, &pre_at, &ls);
    const char *s = te->line;
    x0 -= te->scroll_x;

    /* Selection background. */
    if (has_sel(te)) {
        size_t ss, se;
        sel_range(te, &ss, &se);
        size_t le = prime_textbuf_line_end(&te->tb, line);
        if (se > ls && ss <= le) {
            size_t a = ss > ls ? ss : ls, b = se < le ? se : le;
            int32_t xa = x_of(te, s, n, disp_off(te, a, ls, pre_at));
            int32_t xb = x_of(te, s, n, disp_off(te, b, ls, pre_at));
            if (se > le)
                xb += space_w(te); /* the selection includes the line end */
            fill(layer, x0 + xa, y, x0 + xb - 1, y + lh - 1,
                 lv_palette_darken(LV_PALETTE_BLUE, 2), LV_OPA_COVER);
        }
    }

    /* Preedit segments: background for the focused one, underlines. */
    if (pre_at != SIZE_MAX) {
        prime_segment_t whole = { .length = (uint32_t)te->pre_len, .status = PRIME_SEGMENT_INPUT };
        const prime_segment_t *segs = te->nseg ? te->segs : &whole;
        uint32_t nseg = te->nseg ? te->nseg : 1;
        for (uint32_t i = 0; i < nseg; i++) {
            size_t a = pre_at + segs[i].start, b = a + segs[i].length;
            int32_t xa = x_of(te, s, n, a), xb = x_of(te, s, n, b);
            int32_t th = lh >= 24 ? 2 : 1;
            if (segs[i].status == PRIME_SEGMENT_FOCUSED) {
                fill(layer, x0 + xa, y, x0 + xb - 1, y + lh - 1,
                     lv_palette_darken(LV_PALETTE_TEAL, 3), LV_OPA_COVER);
                th *= 2;
            }
            /* Leave a pixel between segments so boundaries are visible. */
            fill(layer, x0 + xa + 1, y + lh - th, x0 + xb - 2, y + lh - 1, fg, LV_OPA_COVER);
        }
    }

    /* Text, split at tabs. */
    size_t pos = 0, run = 0;
    int32_t x = 0, run_x = 0;
    while (pos < n) {
        uint32_t cp;
        size_t k = prime_utf8_decode(s + pos, n - pos, &cp);
        if (cp == '\t') {
            text_run(te, layer, s + run, pos - run, x0 + run_x, y, fg);
            x += advance(te, cp, x);
            pos += k;
            run = pos;
            run_x = x;
            if (x0 + x > ta->x2)
                return;
            continue;
        }
        x += advance(te, cp, x);
        pos += k;
        if (x0 + x > ta->x2 + 64 && cp != '\t') /* past the right edge */
            break;
    }
    text_run(te, layer, s + run, pos - run, x0 + run_x, y, fg);
}

static void draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target_obj(e);
    te_t *te = get(obj);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t ta, ca;
    const int32_t lh = line_h(te);

    text_area(te, &ta);
    lv_obj_get_content_coords(obj, &ca);
    size_t lines = prime_textbuf_line_count(&te->tb);
    size_t rows = visible_rows(te) + 1;
    for (size_t r = 0; r < rows && te->top_line + r < lines; r++)
        draw_line(te, layer, te->top_line + r, ta.x1, ta.y1 + (int32_t)r * lh, &ta);

    /* Caret. */
    if (te->active && te->caret_on) {
        size_t line;
        int32_t cx = caret_x(te, &line);
        if (line >= te->top_line && line < te->top_line + rows) {
            int32_t x = ta.x1 + cx - te->scroll_x;
            int32_t y = ta.y1 + (int32_t)(line - te->top_line) * lh;
            int32_t w = lh >= 24 ? 2 : 1;
            if (x >= ta.x1 && x <= ta.x2)
                fill(layer, x, y, x + w - 1, y + lh - 1,
                     lv_obj_get_style_text_color(obj, LV_PART_MAIN), LV_OPA_COVER);
        }
    }

    /* Gutter, drawn last so it covers text scrolled to the left. */
    int32_t gw = gutter_w(te);
    if (gw) {
        lv_area_t oc;
        lv_obj_get_coords(obj, &oc);
        lv_color_t bg = lv_obj_get_style_bg_color(obj, LV_PART_MAIN);
        fill(layer, oc.x1 + 1, ca.y1, ta.x1 - 1, ca.y2, bg, LV_OPA_COVER);
        fill(layer, ta.x1 - space_w(te) / 2, ca.y1, ta.x1 - space_w(te) / 2, ca.y2,
             lv_palette_darken(LV_PALETTE_GREY, 2), LV_OPA_COVER);
        size_t cur_line = prime_textbuf_line_of(&te->tb, te->cursor);
        int32_t dw = lv_font_get_glyph_width(font_of(te), '0', 0);
        for (size_t r = 0; r < rows && te->top_line + r < lines; r++) {
            char num[24];
            size_t l = te->top_line + r + 1;
            unsigned d = digits(l);
            size_t k = 0;
            for (size_t v = l; k < d; v /= 10)
                num[d - 1 - k++] = (char)('0' + v % 10);
            int32_t x = ta.x1 - (int32_t)(d + 1) * dw;
            text_run(te, layer, num, d, x, ta.y1 + (int32_t)r * lh,
                     te->top_line + r == cur_line ? lv_palette_lighten(LV_PALETTE_GREY, 2)
                                                  : lv_palette_main(LV_PALETTE_GREY));
        }
    }
}

/* -------------------------------------------------------------- pointer */

static size_t hit(te_t *te, const lv_point_t *p)
{
    lv_area_t ta;
    text_area(te, &ta);
    int32_t row = (p->y - ta.y1) / line_h(te);
    if (p->y < ta.y1)
        row = -1;
    int64_t l = (int64_t)te->top_line + row;
    size_t lines = prime_textbuf_line_count(&te->tb);
    if (l < 0)
        l = 0;
    if (l >= (int64_t)lines)
        l = (int64_t)lines - 1;
    size_t s = prime_textbuf_line_start(&te->tb, (size_t)l);
    size_t e = prime_textbuf_line_end(&te->tb, (size_t)l);
    if (!reserve_line(te, e - s + 1))
        return s;
    size_t n = prime_textbuf_copy(&te->tb, s, e, te->line);
    return s + off_at_x(te, te->line, n, p->x - ta.x1 + te->scroll_x);
}

static void pointer_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target_obj(e);
    te_t *te = get(obj);
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t p;

    if (!indev)
        return;
    lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) {
        if (te->before_click)
            te->before_click(obj, te->before_click_user);
        te->dragging = true;
        te->goal_x = -1;
        move_to(te, hit(te, &p), false);
    } else if (code == LV_EVENT_PRESSING && te->dragging) {
        size_t pos = hit(te, &p);
        if (pos != te->cursor) {
            te->cursor = pos;
            ensure_visible(te);
            changed(te);
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        te->dragging = false;
    }
}

/* ---------------------------------------------------------- lifecycle */

static void blink_cb(lv_timer_t *t)
{
    te_t *te = lv_timer_get_user_data(t);
    if (!te->active)
        return;
    te->caret_on = !te->caret_on;
    lv_obj_invalidate(te->obj);
}

static void other_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target_obj(e);
    te_t *te = get(obj);
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_DELETE) {
        if (te->blink)
            lv_timer_delete(te->blink);
        prime_textbuf_free(&te->tb);
        free(te->pre);
        free(te->line);
        free(te);
        lv_obj_set_user_data(obj, NULL);
    } else if (code == LV_EVENT_SIZE_CHANGED && te) {
        ensure_visible(te);
    }
}

lv_obj_t *prime_textedit_create(lv_obj_t *parent)
{
    te_t *te = calloc(1, sizeof(*te));
    if (!te)
        return NULL;
    lv_obj_t *obj = lv_obj_create(parent);
    if (!obj) {
        free(te);
        return NULL;
    }
    te->obj = obj;
    te->goal_x = -1;
    te->tab_width = 4;
    te->caret_on = true;
    prime_textbuf_init(&te->tb);
    prime_textbuf_set(&te->tb, "", 0);
    lv_obj_set_user_data(obj, te);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_scroll_chain(obj, false);
    lv_obj_set_click_focusable(obj, false);
    lv_obj_add_event_cb(obj, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(obj, pointer_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(obj, pointer_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(obj, pointer_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(obj, pointer_cb, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_add_event_cb(obj, other_cb, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(obj, other_cb, LV_EVENT_SIZE_CHANGED, NULL);
    te->blink = lv_timer_create(blink_cb, BLINK_MS, te);
    return obj;
}

void prime_textedit_set_before_click(lv_obj_t *obj, void (*cb)(lv_obj_t *, void *), void *user)
{
    te_t *te = get(obj);
    te->before_click = cb;
    te->before_click_user = user;
}

/* -------------------------------------------------------------- setters */

void prime_textedit_set_single_line(lv_obj_t *obj, bool en)
{
    get(obj)->single_line = en;
    lv_obj_invalidate(obj);
}

void prime_textedit_set_line_numbers(lv_obj_t *obj, bool en)
{
    get(obj)->line_numbers = en;
    lv_obj_invalidate(obj);
}

void prime_textedit_set_tab_width(lv_obj_t *obj, unsigned spaces)
{
    get(obj)->tab_width = spaces ? spaces : 1;
    lv_obj_invalidate(obj);
}

void prime_textedit_set_active(lv_obj_t *obj, bool active)
{
    te_t *te = get(obj);
    te->active = active;
    te->caret_on = true;
    lv_obj_invalidate(obj);
}

bool prime_textedit_set_text(lv_obj_t *obj, const char *text, size_t len)
{
    te_t *te = get(obj);
    if (!prime_textbuf_set(&te->tb, text, len))
        return false;
    te->cursor = te->anchor = 0;
    te->top_line = 0;
    te->scroll_x = 0;
    te->goal_x = -1;
    te->pre_len = 0;
    te->last_edit = EDIT_OTHER;
    changed(te);
    return true;
}

char *prime_textedit_get_text(lv_obj_t *obj, size_t *len)
{
    te_t *te = get(obj);
    return prime_textbuf_dup(&te->tb, 0, prime_textbuf_length(&te->tb), len);
}

prime_textbuf_t *prime_textedit_buffer(lv_obj_t *obj)
{
    return &get(obj)->tb;
}

bool prime_textedit_modified(lv_obj_t *obj)
{
    return prime_textbuf_modified(&get(obj)->tb);
}

void prime_textedit_mark_saved(lv_obj_t *obj)
{
    prime_textbuf_mark_saved(&get(obj)->tb);
}

bool prime_textedit_insert(lv_obj_t *obj, const char *text, size_t len)
{
    return insert_text(get(obj), text, len, EDIT_TYPE);
}

/* ------------------------------------------------------------- commands */

void prime_textedit_select_all(lv_obj_t *obj)
{
    te_t *te = get(obj);
    te->anchor = 0;
    te->cursor = prime_textbuf_length(&te->tb);
    te->last_edit = EDIT_OTHER;
    ensure_visible(te);
    changed(te);
}

bool prime_textedit_copy(lv_obj_t *obj)
{
    te_t *te = get(obj);
    size_t s, e, n;
    if (!has_sel(te))
        return false;
    sel_range(te, &s, &e);
    char *p = prime_textbuf_dup(&te->tb, s, e, &n);
    if (!p)
        return false;
    free(g_clip);
    g_clip = p;
    g_clip_len = n;
    return true;
}

bool prime_textedit_cut(lv_obj_t *obj)
{
    te_t *te = get(obj);
    if (!prime_textedit_copy(obj))
        return false;
    begin_edit(te, EDIT_OTHER);
    delete_sel(te);
    prime_textbuf_break(&te->tb);
    ensure_visible(te);
    changed(te);
    return true;
}

bool prime_textedit_paste(lv_obj_t *obj)
{
    if (!g_clip_len)
        return false;
    return insert_text(get(obj), g_clip, g_clip_len, EDIT_OTHER);
}

bool prime_textedit_undo(lv_obj_t *obj)
{
    te_t *te = get(obj);
    size_t cur;
    if (!prime_textbuf_undo(&te->tb, &cur))
        return false;
    te->cursor = te->anchor = cur;
    te->last_edit = EDIT_OTHER;
    ensure_visible(te);
    changed(te);
    return true;
}

bool prime_textedit_redo(lv_obj_t *obj)
{
    te_t *te = get(obj);
    size_t cur;
    if (!prime_textbuf_redo(&te->tb, &cur))
        return false;
    te->cursor = te->anchor = cur;
    te->last_edit = EDIT_OTHER;
    ensure_visible(te);
    changed(te);
    return true;
}

size_t prime_textedit_get_cursor(lv_obj_t *obj)
{
    return get(obj)->cursor;
}

void prime_textedit_set_cursor(lv_obj_t *obj, size_t pos, bool extend)
{
    move_to(get(obj), pos, extend);
}

bool prime_textedit_get_selection(lv_obj_t *obj, size_t *start, size_t *end)
{
    te_t *te = get(obj);
    sel_range(te, start, end);
    return has_sel(te);
}

void prime_textedit_select(lv_obj_t *obj, size_t start, size_t end)
{
    te_t *te = get(obj);
    size_t len = prime_textbuf_length(&te->tb);
    te->anchor = start > len ? len : start;
    te->cursor = end > len ? len : end;
    te->last_edit = EDIT_OTHER;
    prime_textbuf_break(&te->tb);
    ensure_visible(te);
    changed(te);
}

void prime_textedit_get_line_col(lv_obj_t *obj, size_t *line, size_t *col)
{
    te_t *te = get(obj);
    size_t l = prime_textbuf_line_of(&te->tb, te->cursor);
    size_t c = 0;
    for (size_t p = prime_textbuf_line_start(&te->tb, l); p < te->cursor;
         p = prime_textbuf_next(&te->tb, p))
        c++;
    *line = l;
    *col = c;
}

void prime_textedit_goto_line(lv_obj_t *obj, size_t line)
{
    te_t *te = get(obj);
    size_t lines = prime_textbuf_line_count(&te->tb);
    if (line >= lines)
        line = lines - 1;
    size_t rows = visible_rows(te);
    te->top_line = line > rows / 2 ? line - rows / 2 : 0;
    move_to(te, prime_textbuf_line_start(&te->tb, line), false);
}

bool prime_textedit_find(lv_obj_t *obj, const char *needle, size_t len, bool forward)
{
    te_t *te = get(obj);
    size_t s, e;
    sel_range(te, &s, &e);
    size_t from = forward ? (has_sel(te) ? s + 1 : te->cursor) : s;
    size_t pos = prime_textbuf_find(&te->tb, from, needle, len, forward, true);
    if (pos == SIZE_MAX)
        return false;
    te->anchor = pos;
    te->cursor = pos + len;
    te->last_edit = EDIT_OTHER;
    prime_textbuf_break(&te->tb);
    ensure_visible(te);
    changed(te);
    return true;
}

void prime_textedit_set_preedit(lv_obj_t *obj, const char *text, size_t len,
                                const prime_segment_t *segs, uint32_t nseg, uint32_t caret)
{
    te_t *te = get(obj);
    if (len > te->pre_cap) {
        char *p = realloc(te->pre, len);
        if (!p)
            return;
        te->pre = p;
        te->pre_cap = len;
    }
    if (len)
        memcpy(te->pre, text, len);
    te->pre_len = len;
    te->nseg = nseg > PREEDIT_MAX_SEGS ? PREEDIT_MAX_SEGS : nseg;
    for (uint32_t i = 0; i < te->nseg; i++) {
        te->segs[i] = segs[i];
        if (te->segs[i].start > len)
            te->segs[i].start = (uint32_t)len;
        if (te->segs[i].length > len - te->segs[i].start)
            te->segs[i].length = (uint32_t)(len - te->segs[i].start);
    }
    te->pre_caret = caret > len ? (uint32_t)len : caret;
    ensure_visible(te);
    te->caret_on = true;
    lv_obj_invalidate(obj);
}

void prime_textedit_get_anchor(lv_obj_t *obj, lv_area_t *area)
{
    te_t *te = get(obj);
    lv_area_t ta;
    size_t line = prime_textbuf_line_of(&te->tb, te->cursor), pre_at, ls;
    size_t n = display_line(te, line, &pre_at, &ls);
    size_t off = pre_at != SIZE_MAX ? pre_at : te->cursor - ls;
    int32_t x = x_of(te, te->line, n, off);
    int32_t x2 = pre_at != SIZE_MAX ? x_of(te, te->line, n, pre_at + te->pre_len) : x;
    text_area(te, &ta);
    int32_t lh = line_h(te);
    int32_t row = line >= te->top_line ? (int32_t)(line - te->top_line) : 0;
    area->x1 = ta.x1 + x - te->scroll_x;
    area->x2 = ta.x1 + x2 - te->scroll_x;
    area->y1 = ta.y1 + row * lh;
    area->y2 = area->y1 + lh - 1;
}

int32_t prime_textedit_line_height(lv_obj_t *obj)
{
    te_t *te = get(obj);
    return line_h(te) + lv_obj_get_style_pad_top(obj, LV_PART_MAIN) +
           lv_obj_get_style_pad_bottom(obj, LV_PART_MAIN) +
           2 * lv_obj_get_style_border_width(obj, LV_PART_MAIN);
}

/* ----------------------------------------------------------------- keys */

static void move_vert(te_t *te, int64_t dl, bool extend)
{
    size_t line;
    int32_t cx = caret_x(te, &line);
    if (te->goal_x < 0)
        te->goal_x = cx;
    int64_t target = (int64_t)line + dl;
    size_t lines = prime_textbuf_line_count(&te->tb);
    size_t pos;
    if (target < 0) {
        pos = 0;
    } else if (target >= (int64_t)lines) {
        pos = prime_textbuf_length(&te->tb);
    } else {
        size_t s = prime_textbuf_line_start(&te->tb, (size_t)target);
        size_t e = prime_textbuf_line_end(&te->tb, (size_t)target);
        if (!reserve_line(te, e - s + 1))
            return;
        size_t n = prime_textbuf_copy(&te->tb, s, e, te->line);
        pos = s + off_at_x(te, te->line, n, te->goal_x);
    }
    int32_t goal = te->goal_x;
    if (dl > 1 || dl < -1) { /* page: scroll with the caret */
        int64_t top = (int64_t)te->top_line + dl;
        int64_t max_top = (int64_t)lines - 1;
        te->top_line = (size_t)(top < 0 ? 0 : top > max_top ? max_top : top);
    }
    move_to(te, pos, extend);
    te->goal_x = goal;
}

static size_t smart_home(te_t *te)
{
    size_t line = prime_textbuf_line_of(&te->tb, te->cursor);
    size_t s = prime_textbuf_line_start(&te->tb, line);
    size_t e = prime_textbuf_line_end(&te->tb, line);
    size_t p = s;
    while (p < e) {
        unsigned char c = prime_textbuf_byte(&te->tb, p);
        if (c != ' ' && c != '\t')
            break;
        p++;
    }
    return te->cursor == p ? s : p;
}

static void delete_range(te_t *te, size_t s, size_t e, edit_kind_t kind)
{
    begin_edit(te, kind);
    prime_textbuf_delete(&te->tb, s, e);
    te->cursor = te->anchor = s;
    te->goal_x = -1;
    ensure_visible(te);
    changed(te);
}

static void newline(te_t *te)
{
    /* Keep the indentation of the current line. */
    size_t line = prime_textbuf_line_of(&te->tb, te->cursor);
    size_t s = prime_textbuf_line_start(&te->tb, line);
    char buf[65];
    size_t n = 0;
    buf[n++] = '\n';
    for (size_t p = s; p < te->cursor && n < sizeof(buf); p++) {
        char c = (char)prime_textbuf_byte(&te->tb, p);
        if (c != ' ' && c != '\t')
            break;
        buf[n++] = c;
    }
    insert_text(te, buf, n, EDIT_OTHER);
}

bool prime_textedit_handle_key(lv_obj_t *obj, const prime_key_event_t *ev)
{
    te_t *te = get(obj);
    unsigned m = ev->mods;
    bool shift = m & PRIME_MOD_SHIFT, ctrl = m & PRIME_MOD_CTRL;
    bool alt = (m & PRIME_MOD_ALT) && !(m & PRIME_MOD_ALTGR);

    if (ev->key == PRIME_KEY_MODIFIER || (ev->flags & PRIME_KEYF_PARTIAL))
        return false;

    if (ctrl && !alt && ev->key == PRIME_KEY_CHAR) {
        switch (ev->code) {
        case 'a': prime_textedit_select_all(obj); return true;
        case 'c': prime_textedit_copy(obj); return true;
        case 'x': prime_textedit_cut(obj); return true;
        case 'v': prime_textedit_paste(obj); return true;
        case 'z':
            if (shift)
                prime_textedit_redo(obj);
            else
                prime_textedit_undo(obj);
            return true;
        case 'y': prime_textedit_redo(obj); return true;
        default: return false;
        }
    }

    size_t len = prime_textbuf_length(&te->tb);
    size_t s, e;
    sel_range(te, &s, &e);
    switch (ev->key) {
    case PRIME_KEY_LEFT:
        te->goal_x = -1;
        if (has_sel(te) && !shift)
            move_to(te, s, false);
        else
            move_to(te, ctrl ? prime_textbuf_word_left(&te->tb, te->cursor)
                             : prime_textbuf_prev(&te->tb, te->cursor), shift);
        return true;
    case PRIME_KEY_RIGHT:
        te->goal_x = -1;
        if (has_sel(te) && !shift)
            move_to(te, e, false);
        else
            move_to(te, ctrl ? prime_textbuf_word_right(&te->tb, te->cursor)
                             : prime_textbuf_next(&te->tb, te->cursor), shift);
        return true;
    case PRIME_KEY_UP:
    case PRIME_KEY_DOWN:
        if (te->single_line)
            return false;
        move_vert(te, ev->key == PRIME_KEY_UP ? -1 : 1, shift);
        return true;
    case PRIME_KEY_PAGE_UP:
    case PRIME_KEY_PAGE_DOWN: {
        if (te->single_line)
            return false;
        int64_t rows = (int64_t)visible_rows(te) - 1;
        if (rows < 1)
            rows = 1;
        move_vert(te, ev->key == PRIME_KEY_PAGE_UP ? -rows : rows, shift);
        return true;
    }
    case PRIME_KEY_HOME:
        te->goal_x = -1;
        move_to(te, ctrl ? 0 : smart_home(te), shift);
        return true;
    case PRIME_KEY_END:
        te->goal_x = -1;
        move_to(te, ctrl ? len
                         : prime_textbuf_line_end(&te->tb,
                                                  prime_textbuf_line_of(&te->tb, te->cursor)),
                shift);
        return true;
    case PRIME_KEY_BACKSPACE:
        if (has_sel(te))
            delete_range(te, s, e, EDIT_OTHER);
        else if (te->cursor > 0)
            delete_range(te,
                         ctrl ? prime_textbuf_word_left(&te->tb, te->cursor)
                              : prime_textbuf_prev(&te->tb, te->cursor),
                         te->cursor, ctrl ? EDIT_OTHER : EDIT_BACKSPACE);
        return true;
    case PRIME_KEY_DELETE:
        if (has_sel(te))
            delete_range(te, s, e, EDIT_OTHER);
        else if (te->cursor < len)
            delete_range(te, te->cursor,
                         ctrl ? prime_textbuf_word_right(&te->tb, te->cursor)
                              : prime_textbuf_next(&te->tb, te->cursor),
                         ctrl ? EDIT_OTHER : EDIT_DELETE);
        return true;
    case PRIME_KEY_ENTER:
        if (te->single_line) {
            lv_obj_send_event(obj, LV_EVENT_READY, NULL);
            return true;
        }
        newline(te);
        return true;
    case PRIME_KEY_TAB:
        if (te->single_line || ctrl || alt)
            return false;
        insert_text(te, "\t", 1, EDIT_TYPE);
        return true;
    default:
        break;
    }

    /* Printable characters. */
    if (ev->text >= 0x20 && ev->text != 0x7f && !ctrl && !alt && !(m & PRIME_MOD_SUPER)) {
        char u[4];
        size_t n = prime_utf8_encode(ev->text, u);
        if (n)
            insert_text(te, u, n, EDIT_TYPE);
        return true;
    }
    return false;
}
