/* SPDX-License-Identifier: MPL-2.0 */
/* IME front end: see prime_ime_ui.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime_client.h"
#include "prime_ime_ui.h"
#include "prime_platform.h"
#include "prime_textedit.h"

#define MAX_ROWS 9

struct prime_ime_ui {
    prime_client_t *client; /* PrimeDxe or an in-process engine */
    lv_obj_t *target;
    const lv_font_t *font;
    uint32_t load_ms;
    void (*state_cb)(void *user);
    void *state_user;

    lv_obj_t *win;
    lv_obj_t *row[MAX_ROWS];
    lv_obj_t *num[MAX_ROWS];
    lv_obj_t *text[MAX_ROWS];
    lv_obj_t *comment[MAX_ROWS];
    lv_obj_t *footer;
};

/* -------------------------------------------------------------- host */

static void *host_alloc(void *user, size_t size)
{
    (void)user;
    return malloc(size);
}

static void host_free(void *user, void *ptr)
{
    (void)user;
    free(ptr);
}

static prime_status_t host_read(void *user, const char *path, void **data, size_t *size)
{
    (void)user;
    return prime_platform_read_asset(path, data, size);
}

static void host_free_file(void *user, void *data)
{
    (void)user;
    prime_platform_free_file(data);
}

static void host_log(void *user, const char *msg)
{
    (void)user;
    prime_platform_log("ime: %s", msg);
}

static prime_status_t host_write(void *user, const char *path, const void *data, size_t size)
{
    (void)user;
    return prime_platform_replace_file(path, data, size);
}

static prime_status_t host_write_restore(void *user, const char *path)
{
    (void)user;
    return prime_platform_restore_file(path);
}

/* ---------------------------------------------------- candidate window */

static int32_t unit(const prime_ime_ui_t *ui)
{
    int32_t h = ui->font ? lv_font_get_line_height(ui->font) : 16;
    return h / 8 > 1 ? h / 8 : 1;
}

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static void build_window(prime_ime_ui_t *ui)
{
    int32_t u = unit(ui);
    ui->win = plain(lv_layer_top());
    lv_obj_set_style_bg_color(ui->win, lv_color_hex(0x20242c), 0);
    lv_obj_set_style_bg_opa(ui->win, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ui->win, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_set_style_border_width(ui->win, 1, 0);
    lv_obj_set_style_pad_all(ui->win, u, 0);
    lv_obj_set_style_text_color(ui->win, lv_color_hex(0xe0e0e0), 0);
    if (ui->font)
        lv_obj_set_style_text_font(ui->win, ui->font, 0);
    lv_obj_set_flex_flow(ui->win, LV_FLEX_FLOW_COLUMN);

    for (int i = 0; i < MAX_ROWS; i++) {
        lv_obj_t *r = plain(ui->win);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_hor(r, u * 2, 0);
        lv_obj_set_style_pad_column(r, u * 2, 0);
        lv_obj_set_style_bg_color(r, lv_palette_darken(LV_PALETTE_TEAL, 2), 0);
        ui->row[i] = r;
        ui->num[i] = lv_label_create(r);
        lv_obj_set_style_text_color(ui->num[i], lv_palette_lighten(LV_PALETTE_GREY, 1), 0);
        ui->text[i] = lv_label_create(r);
        ui->comment[i] = lv_label_create(r);
        lv_obj_set_style_text_color(ui->comment[i], lv_palette_main(LV_PALETTE_GREY), 0);
    }
    ui->footer = lv_label_create(ui->win);
    lv_obj_set_style_text_color(ui->footer, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_set_style_pad_hor(ui->footer, u * 2, 0);
    lv_obj_set_hidden(ui->win, true);
}

static void set_label(lv_obj_t *l, const char *s, size_t n)
{
    char buf[256];
    if (n >= sizeof(buf))
        n = sizeof(buf) - 1;
    memcpy(buf, s, n);
    buf[n] = '\0';
    lv_label_set_text(l, buf);
}

static void update_window(prime_ime_ui_t *ui)
{
    prime_state_t st;
    prime_candidate_t cand[MAX_ROWS];

    prime_client_get_state(ui->client, &st);
    if (!ui->target || !st.candidate_count) {
        lv_obj_set_hidden(ui->win, true);
        return;
    }
    uint32_t ps = st.page_size < MAX_ROWS ? st.page_size : MAX_ROWS;
    uint32_t n = prime_client_get_candidates(ui->client, st.page_start, cand, ps);
    for (uint32_t i = 0; i < MAX_ROWS; i++) {
        bool show = i < n;
        lv_obj_set_hidden(ui->row[i], !show);
        if (!show)
            continue;
        char num[8];
        snprintf(num, sizeof(num), "%u.", (unsigned)(i + 1));
        lv_label_set_text(ui->num[i], num);
        set_label(ui->text[i], cand[i].text, cand[i].text_len);
        set_label(ui->comment[i], cand[i].comment, cand[i].comment_len);
        lv_obj_set_hidden(ui->comment[i], cand[i].comment_len == 0);
        bool hl = st.page_start + i == st.highlight;
        lv_obj_set_style_bg_opa(ui->row[i], hl ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
    uint32_t pages = (st.candidate_count + st.page_size - 1) / st.page_size;
    if (pages > 1) {
        char f[48];
        snprintf(f, sizeof(f), "%u/%u", (unsigned)(st.page_start / st.page_size + 1),
                 (unsigned)pages);
        lv_label_set_text(ui->footer, f);
    }
    lv_obj_set_hidden(ui->footer, pages <= 1);

    /* Below the preedit, or above it when there is no room. */
    lv_obj_set_hidden(ui->win, false);
    lv_obj_move_foreground(ui->win);
    /* Rows as wide as the widest one, so the highlight spans the window. */
    for (uint32_t i = 0; i < MAX_ROWS; i++)
        lv_obj_set_width(ui->row[i], LV_SIZE_CONTENT);
    lv_obj_update_layout(ui->win);
    int32_t rw = 0;
    for (uint32_t i = 0; i < n; i++) {
        int32_t w = lv_obj_get_width(ui->row[i]);
        rw = w > rw ? w : rw;
    }
    for (uint32_t i = 0; i < n; i++)
        lv_obj_set_width(ui->row[i], rw);
    lv_obj_update_layout(ui->win);
    lv_area_t a;
    prime_textedit_get_anchor(ui->target, &a);
    int32_t w = lv_obj_get_width(ui->win), h = lv_obj_get_height(ui->win);
    int32_t sw = lv_obj_get_width(lv_layer_top());
    int32_t sh = lv_obj_get_height(lv_layer_top());
    int32_t x = a.x1 - unit(ui) * 3, y = a.y2 + 1 + unit(ui);
    if (y + h > sh)
        y = a.y1 - h - unit(ui);
    if (x + w > sw)
        x = sw - w;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    lv_obj_set_pos(ui->win, x, y);
}

/* ---------------------------------------------------------------- core */

static void refresh(prime_ime_ui_t *ui)
{
    if (ui->target) {
        size_t plen;
        prime_segment_t segs[PRIME_MAX_SEGMENTS];
        prime_state_t st;
        const char *pre = prime_client_preedit(ui->client, &plen);
        uint32_t nseg = PRIME_MAX_SEGMENTS;
        if (prime_client_get_segments(ui->client, segs, &nseg) != PRIME_OK)
            nseg = 0;
        prime_client_get_state(ui->client, &st);
        prime_textedit_set_preedit(ui->target, pre, plen, segs, nseg,
                                   st.cursor);
    }
    update_window(ui);
}

/* The core keeps committed text until it is consumed. Remove it only once
 * the editor has inserted it; if the editor runs out of space, the same
 * bytes are delivered before another key is accepted. */
static bool deliver_commit(prime_ime_ui_t *ui)
{
    size_t n;
    const char *text;
    if (prime_client_read_commit(ui->client, &text, &n) != PRIME_OK)
        return false;
    if (!n)
        return true;
    if (ui->target && !prime_textedit_insert(ui->target, text, n))
        return false;
    prime_client_consume_commit(ui->client, n); /* no target: nowhere to type it */
    return true;
}

static bool commit_pending(const prime_ime_ui_t *ui)
{
    prime_state_t st;
    prime_client_get_state(ui->client, &st);
    return st.commit_pending != 0;
}

static bool apply(prime_ime_ui_t *ui, uint32_t r)
{
    if ((r & PRIME_RESULT_COMMIT) && !deliver_commit(ui))
        return false;
    if (r & (PRIME_RESULT_COMMIT | PRIME_RESULT_UPDATE | PRIME_RESULT_STATE))
        refresh(ui);
    if ((r & PRIME_RESULT_STATE) && ui->state_cb)
        ui->state_cb(ui->state_user);
    return true;
}

static void before_click(lv_obj_t *obj, void *user)
{
    prime_ime_ui_t *ui = user;
    (void)obj;
    prime_ime_ui_commit(ui);
}

prime_ime_ui_t *prime_ime_ui_create(const lv_font_t *font)
{
    prime_ime_ui_t *ui = calloc(1, sizeof(*ui));
    if (!ui)
        return NULL;
    ui->font = font;

    uint32_t t0 = prime_platform_ticks_ms();
    void *data = NULL;
    size_t size = 0;
    if (prime_platform_read_file("prime.ini", &data, &size) != PRIME_OK)
        data = NULL;
    prime_client_config_t cfg = {
        .host = { NULL, host_alloc, host_free, host_read, host_free_file, host_log, host_write, host_write_restore },
        .ini = data,
        .ini_len = size,
        .ticks_ms = prime_platform_ticks_ms,
        .efi_image = prime_platform_efi_image(),
        .efi_system_table = prime_platform_efi_system_table(),
    };
    /* The context opens the first method; the others open when selected
     * (with a resident driver, they may be open already). */
    prime_status_t st = prime_client_open(&cfg, &ui->client);
    if (data)
        prime_platform_free_file(data);
    if (st != PRIME_OK) {
        free(ui);
        return NULL;
    }
    ui->load_ms = prime_platform_ticks_ms() - t0;
    prime_platform_log("ime: %u method(s) through %s, first opened in %u ms",
                       (unsigned)prime_client_method_count(ui->client),
                       prime_client_mode_name(prime_client_mode(ui->client)),
                       (unsigned)ui->load_ms);
    build_window(ui);
    return ui;
}

void prime_ime_ui_destroy(prime_ime_ui_t *ui)
{
    if (!ui)
        return;
    if (ui->target)
        prime_textedit_set_before_click(ui->target, NULL, NULL);
    lv_obj_delete(ui->win);
    prime_client_close(ui->client);
    free(ui);
}

void prime_ime_ui_set_font(prime_ime_ui_t *ui, const lv_font_t *font)
{
    ui->font = font;
    lv_obj_set_style_text_font(ui->win, font, 0);
    int32_t u = unit(ui);
    lv_obj_set_style_pad_all(ui->win, u, 0);
    for (int i = 0; i < MAX_ROWS; i++) {
        lv_obj_set_style_pad_hor(ui->row[i], u * 2, 0);
        lv_obj_set_style_pad_column(ui->row[i], u * 2, 0);
    }
    update_window(ui);
}

bool prime_ime_ui_set_target(prime_ime_ui_t *ui, lv_obj_t *textedit)
{
    if (ui->target == textedit)
        return true;
    if (!prime_ime_ui_commit(ui))
        return false;
    if (ui->target) {
        prime_textedit_set_preedit(ui->target, "", 0, NULL, 0, 0);
        prime_textedit_set_before_click(ui->target, NULL, NULL);
    }
    ui->target = textedit;
    if (textedit)
        prime_textedit_set_before_click(textedit, before_click, ui);
    refresh(ui);
    return true;
}

bool prime_ime_ui_key(prime_ime_ui_t *ui, const prime_key_event_t *ev)
{
    if (commit_pending(ui)) {
        if (!deliver_commit(ui))
            return true;
        refresh(ui);
    }
    uint32_t t0 = prime_platform_ticks_ms();
    uint32_t r;
    if (prime_client_process_key(ui->client, ev, &r) != PRIME_OK)
        return true; /* not handled and the context is unchanged: drop the key */
    if (ev->action == PRIME_ACTION_METHOD_NEXT) {
        /* A method's dictionary is read the first time it is selected. */
        prime_method_info_t info = { 0 };
        prime_ime_ui_method_info(ui, &info);
        prime_platform_log("ime: method %s ready in %u ms", info.id ? info.id : "-",
                           (unsigned)(prime_platform_ticks_ms() - t0));
    }
    return !apply(ui, r) || (r & PRIME_RESULT_CONSUMED) != 0;
}

bool prime_ime_ui_commit(prime_ime_ui_t *ui)
{
    if (commit_pending(ui)) {
        if (!deliver_commit(ui))
            return false;
        refresh(ui);
    }
    if (!prime_ime_ui_composing(ui))
        return true;
    uint32_t r;
    if (prime_client_commit(ui->client, &r) != PRIME_OK)
        return false;
    return apply(ui, r | PRIME_RESULT_UPDATE);
}

void prime_ime_ui_set_state_cb(prime_ime_ui_t *ui, void (*cb)(void *user), void *user)
{
    ui->state_cb = cb;
    ui->state_user = user;
}

bool prime_ime_ui_enabled(const prime_ime_ui_t *ui)
{
    prime_state_t st;
    prime_client_get_state(ui->client, &st);
    return st.enabled;
}

bool prime_ime_ui_composing(const prime_ime_ui_t *ui)
{
    prime_state_t st;
    prime_client_get_state(ui->client, &st);
    return st.commit_pending || st.composing;
}

uint32_t prime_ime_ui_method_count(const prime_ime_ui_t *ui)
{
    return prime_client_method_count(ui->client);
}

void prime_ime_ui_method_info(const prime_ime_ui_t *ui, prime_method_info_t *info)
{
    prime_state_t st;
    memset(info, 0, sizeof(*info));
    prime_client_get_state(ui->client, &st);
    if (st.method != PRIME_METHOD_NONE)
        prime_client_method_info(ui->client, st.method, info);
}

uint32_t prime_ime_ui_load_ms(const prime_ime_ui_t *ui)
{
    return ui->load_ms;
}

const char *prime_ime_ui_backend(const prime_ime_ui_t *ui)
{
    return prime_client_mode_name(prime_client_mode(ui->client));
}
