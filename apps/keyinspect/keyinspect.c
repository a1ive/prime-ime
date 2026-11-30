/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PRIME Keyboard Inspector (plan.md §7.1, M0).
 *
 * Shows exactly what the firmware (or SDL) reports for each key press, the
 * normalized PRIME key event, and the logical action the keymap assigns.
 * Also exercises the Unifont loader, the PRIME LVGL keyboard indev and the
 * IME core: keys go through a PRIME client (prime_client.h) before they reach the text
 * field, with a one-line preedit / candidate display (the real candidate
 * window comes with Notepad, M2).
 *
 *   F2      switch unifont.bin / unifont_jp.bin
 *   F12     IME on/off (default keymap)
 *   F11     next input method
 *   Ctrl+Q  quit
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime.h"
#include "prime_client.h"
#include "prime_platform_lv.h"
#include "prime_unifont.h"

#define LOG_ROWS 64

typedef struct {
    prime_key_event_t ev;
    uint32_t seq;
    uint32_t time_ms;
} log_entry_t;

static struct {
    prime_keymap_t keymap;
    prime_layout_t layout;
    char layout_file[64];
    char firmware_layout[16];
    char font_file[64];
    int32_t res_w, res_h;
    int scale;

    void *font_data;
    size_t font_size;
    lv_font_t *font;     /* UI font */
    lv_font_t *font_big; /* last-key display */
    bool font_jp;

    lv_obj_t *lbl_header;
    lv_obj_t *lbl_key;
    lv_obj_t *lbl_detail;
    lv_obj_t *lbl_raw;
    lv_obj_t *lbl_stats;
    lv_obj_t *table;
    lv_obj_t *textarea;
    lv_obj_t *lbl_sample;
    lv_obj_t *lbl_status;
    lv_obj_t *lbl_ime;

    prime_client_t *ime; /* PrimeDxe or an in-process engine */
    uint32_t ime_load_ms;

    log_entry_t log[LOG_ROWS];
    unsigned log_count;
    uint32_t seq;
    uint32_t n_events;
    uint32_t n_shift_valid;
    uint32_t n_toggle_valid;
    uint32_t n_ctrl_code;
} app;

/* --------------------------------------------------------------- config --- */

static bool config_cb(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                      unsigned line)
{
    char v[64];
    size_t n = value.len < sizeof(v) - 1 ? value.len : sizeof(v) - 1;

    (void)user;
    (void)line;
    memcpy(v, value.ptr, n);
    v[n] = '\0';
    if (prime_span_eq(section, "display") && prime_span_eq(key, "resolution")) {
        char *end;
        long w = strtol(v, &end, 10), h = 0;
        if (*end == 'x' || *end == 'X')
            h = strtol(end + 1, &end, 10);
        if (w > 0 && h > 0 && w <= 16384 && h <= 16384) {
            app.res_w = (int32_t)w;
            app.res_h = (int32_t)h;
        }
    } else if (prime_span_eq(section, "display") && prime_span_eq(key, "scale")) {
        long s = strtol(v, NULL, 10);
        if (s >= 0 && s <= 8)
            app.scale = (int)s;
    } else if (prime_span_eq(section, "font") && prime_span_eq(key, "file") && n) {
        snprintf(app.font_file, sizeof(app.font_file), "%s", v);
    } else if (prime_span_eq(section, "keyboard") && prime_span_eq(key, "layout") && n) {
        snprintf(app.layout_file, sizeof(app.layout_file), "layouts/%s.ini", v);
    } else if (prime_span_eq(section, "keyboard") && prime_span_eq(key, "firmware_layout")) {
        snprintf(app.firmware_layout, sizeof(app.firmware_layout), "%s", v);
    }
    return true;
}

static void load_config(void)
{
    void *data;
    size_t size;

    snprintf(app.layout_file, sizeof(app.layout_file), "layouts/ansi.ini");
    snprintf(app.font_file, sizeof(app.font_file), "fonts/unifont.bin");
    if (prime_platform_read_file("prime.ini", &data, &size) == PRIME_OK) {
        unsigned bad = 0;
        if (prime_ini_parse(data, size, config_cb, NULL, &bad) != PRIME_OK)
            prime_platform_log("prime.ini: syntax error at line %u", bad);
        prime_platform_free_file(data);
    } else {
        prime_platform_log("prime.ini not found, using defaults");
    }

    prime_platform_load_keyboard(app.layout_file, app.firmware_layout, &app.keymap, &app.layout);
}

/* ------------------------------------------------------------------ IME --- */

static void *ime_alloc(void *user, size_t size)
{
    (void)user;
    return malloc(size);
}

static void ime_free(void *user, void *ptr)
{
    (void)user;
    free(ptr);
}

static prime_status_t ime_read(void *user, const char *path, void **data, size_t *size)
{
    (void)user;
    return prime_platform_read_file(path, data, size);
}

static void ime_free_file(void *user, void *data)
{
    (void)user;
    prime_platform_free_file(data);
}

static void ime_log(void *user, const char *msg)
{
    (void)user;
    prime_platform_log("ime: %s", msg);
}

static prime_status_t ime_write(void *user, const char *path, const void *data, size_t size)
{
    (void)user;
    return prime_platform_replace_file(path, data, size);
}

static prime_status_t ime_write_restore(void *user, const char *path)
{
    (void)user;
    return prime_platform_restore_file(path);
}

static void load_ime(void)
{
    void *data = NULL;
    size_t size = 0;
    uint32_t t0 = prime_platform_ticks_ms();

    if (prime_platform_read_file("prime.ini", &data, &size) != PRIME_OK)
        data = NULL;
    prime_client_config_t cfg = {
        .host = { NULL, ime_alloc, ime_free, ime_read, ime_free_file, ime_log, ime_write, ime_write_restore },
        .ini = data,
        .ini_len = size,
        .ticks_ms = prime_platform_ticks_ms,
        .efi_image = prime_platform_efi_image(),
        .efi_system_table = prime_platform_efi_system_table(),
    };
    /* The context opens the first method; the others open when selected. */
    if (prime_client_open(&cfg, &app.ime) != PRIME_OK || !prime_client_method_count(app.ime)) {
        prime_client_close(app.ime);
        app.ime = NULL;
    }
    if (data)
        prime_platform_free_file(data);
    app.ime_load_ms = prime_platform_ticks_ms() - t0;
    if (app.ime)
        prime_platform_log("ime: %u method(s) through %s, first opened in %u ms",
                           (unsigned)prime_client_method_count(app.ime),
                           prime_client_mode_name(prime_client_mode(app.ime)),
                           (unsigned)app.ime_load_ms);
}

static void update_ime(void)
{
    char buf[512];
    size_t n = 0;
    prime_state_t st;
    prime_candidate_t cand[9];

    if (!app.ime) {
        lv_label_set_text(app.lbl_ime, "IME: no input method loaded (see prime.ini [ime])");
        return;
    }
    prime_client_get_state(app.ime, &st);
    size_t plen;
    const char *pre = prime_client_preedit(app.ime, &plen);
    n += (size_t)snprintf(buf + n, sizeof(buf) - n, "Preedit [%.*s]  ", (int)plen, pre);
    uint32_t count = prime_client_get_candidates(app.ime, st.page_start, cand,
                                                  st.page_size < 9 ? st.page_size : 9);
    for (uint32_t i = 0; i < count && n < sizeof(buf); i++) {
        bool hl = st.page_start + i == st.highlight;
        n += (size_t)snprintf(buf + n, sizeof(buf) - n, "%s%u.%.*s%.*s%s ", hl ? "[" : " ",
                              (unsigned)(i + 1), (int)cand[i].text_len, cand[i].text,
                              (int)cand[i].comment_len, cand[i].comment, hl ? "]" : " ");
    }
    if (st.candidate_count && n < sizeof(buf))
        snprintf(buf + n, sizeof(buf) - n, "  (%u/%u)",
                 (unsigned)(st.page_start / st.page_size + 1),
                 (unsigned)((st.candidate_count + st.page_size - 1) / st.page_size));
    lv_label_set_text(app.lbl_ime, buf);
}

/* ----------------------------------------------------------------- font --- */

static bool load_font(const char *file)
{
    void *data;
    size_t size;

    if (prime_platform_read_file(file, &data, &size) != PRIME_OK) {
        prime_platform_log("%s: cannot read", file);
        return false;
    }
    const lv_font_t *fb = app.scale >= 2 ? &lv_font_montserrat_32 : &lv_font_montserrat_16;
    lv_font_t *f = prime_unifont_create(data, size, (unsigned)app.scale, fb);
    lv_font_t *fbig = prime_unifont_create(data, size, (unsigned)app.scale * 2,
                                           &lv_font_montserrat_32);
    if (!f || !fbig) {
        prime_platform_log("%s: invalid font file", file);
        prime_unifont_destroy(f);
        prime_unifont_destroy(fbig);
        prime_platform_free_file(data);
        return false;
    }

    lv_font_t *old = app.font, *old_big = app.font_big;
    void *old_data = app.font_data;
    app.font = f;
    app.font_big = fbig;
    app.font_data = data;
    app.font_size = size;
    snprintf(app.font_file, sizeof(app.font_file), "%s", file);
    app.font_jp = strstr(file, "_jp") != NULL;

    lv_obj_set_style_text_font(lv_screen_active(), app.font, 0);
    if (app.lbl_key)
        lv_obj_set_style_text_font(app.lbl_key, app.font_big, 0);
    /* Children inherit the screen font; free the old one only afterwards. */
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    prime_unifont_destroy(old);
    prime_unifont_destroy(old_big);
    if (old_data)
        prime_platform_free_file(old_data);
    prime_platform_log("font: %s (%u bytes), %s", file, (unsigned)size, prime_unifont_info(f));
    return true;
}

/* ------------------------------------------------------------ formatting --- */

static void format_raw_source(const prime_key_event_t *ev, char *buf, size_t size);

static void format_mods(unsigned mods, char *buf, size_t size)
{
    snprintf(buf, size, "%s%s%s%s%s%s%s%s%s",
             mods & PRIME_MOD_CTRL ? "Ctrl " : "", mods & PRIME_MOD_SHIFT ? "Shift " : "",
             (mods & PRIME_MOD_ALT) && !(mods & PRIME_MOD_ALTGR) ? "Alt " : "",
             mods & PRIME_MOD_ALTGR ? "AltGr " : "", mods & PRIME_MOD_SUPER ? "Super " : "",
             mods & PRIME_MOD_CAPS_LOCK ? "[Caps] " : "",
             mods & PRIME_MOD_NUM_LOCK ? "[Num] " : "",
             mods & PRIME_MOD_SCROLL_LOCK ? "[Scroll] " : "",
             mods & PRIME_MOD_UNKNOWN ? "(state unknown)" : "");
    if (!buf[0])
        snprintf(buf, size, "-");
}

static void format_text(const prime_key_event_t *ev, char *buf, size_t size)
{
    if (ev->text) {
        char u[5] = { 0 };
        prime_utf8_encode(ev->text, u);
        snprintf(buf, size, "U+%04X \"%s\"", (unsigned)ev->text, ev->text == ' ' ? "␣" : u);
    } else {
        snprintf(buf, size, "-");
    }
}

static void format_raw(const prime_key_event_t *ev, char *buf, size_t size)
{
    size_t n;

    format_raw_source(ev, buf, size);
    n = strlen(buf);
    if ((ev->flags & PRIME_KEYF_REMAPPED) && n < size)
        snprintf(buf + n, size - n, "\nRemapped by layout (firmware typed U+%04X)",
                 (unsigned)ev->raw_char);
}

static void format_raw_source(const prime_key_event_t *ev, char *buf, size_t size)
{
    switch (ev->source) {
    case PRIME_KEY_SOURCE_UEFI_TEXT_INPUT_EX:
        snprintf(buf, size,
                 "ScanCode       0x%04X\nUnicodeChar    0x%04X\n"
                 "KeyShiftState  0x%08X %s\nKeyToggleState 0x%02X %s",
                 (unsigned)ev->raw_scan, (unsigned)ev->raw_char, (unsigned)ev->raw_shift,
                 (ev->raw_shift & 0x80000000u) ? "(valid)" : "(NOT valid)",
                 (unsigned)ev->raw_toggle, (ev->raw_toggle & 0x80u) ? "(valid)" : "(NOT valid)");
        break;
    case PRIME_KEY_SOURCE_UEFI_TEXT_INPUT:
        snprintf(buf, size,
                 "ScanCode       0x%04X\nUnicodeChar    0x%04X\n"
                 "(EFI_SIMPLE_TEXT_INPUT_PROTOCOL: no shift state)",
                 (unsigned)ev->raw_scan, (unsigned)ev->raw_char);
        break;
    case PRIME_KEY_SOURCE_SDL:
        snprintf(buf, size,
                 "SDL scancode   %u\nSDL keycode    0x%08X\nSDL mod        0x%04X\n"
                 "platform scan  0x%04X",
                 (unsigned)ev->raw_scan, (unsigned)ev->raw_char, (unsigned)ev->raw_shift,
                 (unsigned)ev->raw_toggle);
        break;
    default:
        snprintf(buf, size, "-");
        break;
    }
}

static void format_key(const prime_key_event_t *ev, char *buf, size_t size)
{
    if (ev->key == PRIME_KEY_MODIFIER) {
        snprintf(buf, size, "(modifier)");
        return;
    }
    /* Show the modifiers that take part in keymap matching; Shift is part of
     * the character for non-letters ('!' rather than Shift+1). */
    unsigned mods = ev->mods & (PRIME_MOD_MATCH_MASK | PRIME_MOD_ALTGR);
    if (ev->key == PRIME_KEY_CHAR && !(ev->code >= 'a' && ev->code <= 'z'))
        mods &= ~PRIME_MOD_SHIFT;
    prime_key_format((prime_key_t)ev->key, ev->code, mods, buf, size);
}

/* --------------------------------------------------------------- update --- */

static void update_status(void)
{
    char toggle[64], method[64];
    prime_state_t st = { 0 };
    prime_method_info_t info = { 0 };

    prime_keymap_describe(&app.keymap, PRIME_ACTION_IME_TOGGLE, toggle, sizeof(toggle));
    prime_keymap_describe(&app.keymap, PRIME_ACTION_METHOD_NEXT, method, sizeof(method));
    if (app.ime) {
        prime_client_get_state(app.ime, &st);
        prime_client_method_info(app.ime, st.method, &info);
    }
    lv_label_set_text_fmt(app.lbl_status,
                          "IME: %s (%s)   Method: %s (%s, %s, loaded in %u ms)   Layout: %s "
                          "(firmware: %s)   Font: %s (F2)   Quit: Ctrl+Q",
                          st.enabled ? "ON" : "OFF", toggle[0] ? toggle : "unbound",
                          info.name ? info.name : "-", method[0] ? method : "unbound",
                          app.ime ? prime_client_mode_name(prime_client_mode(app.ime)) : "none",
                          (unsigned)app.ime_load_ms,
                          app.keymap.name[0] ? app.keymap.name : app.layout_file,
                          prime_platform_firmware_layout_name(), app.font_file);
}

static void update_stats(void)
{
    lv_label_set_text_fmt(app.lbl_stats,
                          "Events: %u   shift state valid: %u   toggle state valid: %u   "
                          "ASCII control codes: %u",
                          (unsigned)app.n_events, (unsigned)app.n_shift_valid,
                          (unsigned)app.n_toggle_valid, (unsigned)app.n_ctrl_code);
}

static void update_table(void)
{
    char key[64], text[32];
    unsigned rows = app.log_count < LOG_ROWS ? app.log_count : LOG_ROWS;

    lv_table_set_row_count(app.table, rows + 1);
    for (unsigned r = 0; r < rows; r++) {
        const log_entry_t *e = &app.log[(app.seq - 1 - r) % LOG_ROWS];
        format_key(&e->ev, key, sizeof(key));
        format_text(&e->ev, text, sizeof(text));
        lv_table_set_cell_value_fmt(app.table, r + 1, 0, "%u", (unsigned)e->seq);
        lv_table_set_cell_value(app.table, r + 1, 1, key);
        lv_table_set_cell_value(app.table, r + 1, 2, text);
        lv_table_set_cell_value(app.table, r + 1, 3,
                                e->ev.action ? prime_action_name((prime_action_t)e->ev.action) : "");
        lv_table_set_cell_value_fmt(app.table, r + 1, 4, "%X %X %X",
                                    (unsigned)e->ev.raw_scan, (unsigned)e->ev.raw_char,
                                    (unsigned)e->ev.raw_shift);
    }
}

static void show_event(const prime_key_event_t *ev)
{
    char key[64], mods[96], text[48], raw[256];

    format_key(ev, key, sizeof(key));
    format_mods(ev->mods, mods, sizeof(mods));
    format_text(ev, text, sizeof(text));
    format_raw(ev, raw, sizeof(raw));

    lv_label_set_text(app.lbl_key, key);
    lv_label_set_text_fmt(app.lbl_detail,
                          "key       %s\nmodifiers %s\ntext      %s\naction    %s\nflags     %s%s%s%s%s",
                          prime_key_name((prime_key_t)ev->key), mods, text,
                          ev->action ? prime_action_name((prime_action_t)ev->action) : "-",
                          ev->flags & PRIME_KEYF_CTRL_CODE ? "ctrl-code " : "",
                          ev->flags & PRIME_KEYF_REPEAT ? "repeat " : "",
                          ev->flags & PRIME_KEYF_PARTIAL ? "partial " : "",
                          ev->flags & PRIME_KEYF_KEYPAD ? "keypad " : "",
                          ev->flags & PRIME_KEYF_REMAPPED ? "remapped " : "");
    lv_label_set_text(app.lbl_raw, raw);
}

static bool key_hook(void *user, const prime_key_event_t *ev)
{
    (void)user;

    log_entry_t *e = &app.log[app.seq % LOG_ROWS];
    e->ev = *ev;
    e->seq = ++app.seq;
    e->time_ms = prime_platform_ticks_ms();
    app.log_count++;
    app.n_events++;
    if (ev->raw_shift & 0x80000000u)
        app.n_shift_valid++;
    if (ev->raw_toggle & 0x80u)
        app.n_toggle_valid++;
    if (ev->flags & PRIME_KEYF_CTRL_CODE)
        app.n_ctrl_code++;
    if (ev->source == PRIME_KEY_SOURCE_SDL) {
        /* The validity bits are UEFI concepts; SDL always knows its state. */
        app.n_shift_valid = app.n_toggle_valid = app.n_events;
    }

    show_event(ev);
    update_table();
    update_stats();

    if (ev->key == PRIME_KEY_CHAR && ev->code == 'q' && (ev->mods & PRIME_MOD_CTRL)) {
        prime_platform_quit();
        return true;
    }
    if (ev->key == PRIME_KEY_F2) {
        load_font(app.font_jp ? "fonts/unifont.bin" : "fonts/unifont_jp.bin");
        update_status();
        return true;
    }
    if (!app.ime)
        return false;

    uint32_t r;
    if (prime_client_process_key(app.ime, ev, &r) != PRIME_OK)
        return true; /* not handled and the context is unchanged: drop the key */
    /* Committed text stays pending until it has been inserted. */
    size_t n;
    const char *c = prime_client_peek_commit(app.ime, &n);
    char *text = n ? malloc(n + 1) : NULL;
    if (text) {
        memcpy(text, c, n);
        text[n] = '\0';
        lv_textarea_add_text(app.textarea, text);
        free(text);
        prime_client_consume_commit(app.ime, n);
    }
    if (r & (PRIME_RESULT_UPDATE | PRIME_RESULT_COMMIT))
        update_ime();
    if (r & PRIME_RESULT_STATE) {
        update_status();
        update_ime();
    }
    return (r & PRIME_RESULT_CONSUMED) != 0;
}

/* ------------------------------------------------------------------- UI --- */

static lv_obj_t *panel(lv_obj_t *parent, const char *title)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(p, 8 * app.scale, 0);
    lv_obj_set_style_pad_row(p, 4 * app.scale, 0);
    lv_obj_t *t = lv_label_create(p);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_color(t, lv_palette_main(LV_PALETTE_AMBER), 0);
    return p;
}

static void build_ui(lv_display_t *disp)
{
    lv_obj_t *scr = lv_screen_active();
    int32_t pad = 6 * app.scale;

    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(scr, pad, 0);
    lv_obj_set_style_pad_row(scr, pad, 0);

    app.lbl_header = lv_label_create(scr);
    lv_label_set_text_fmt(app.lbl_header, "PRIME Keyboard Inspector %s   ·   %s   ·   %s   ·   %dx%d",
                          PRIME_VERSION_STRING, prime_platform_name(),
                          prime_platform_keyboard_backend(),
                          (int)lv_display_get_horizontal_resolution(disp),
                          (int)lv_display_get_vertical_resolution(disp));

    lv_obj_t *row = lv_obj_create(scr);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_grow(row, 1);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, pad, 0);

    lv_obj_t *left = panel(row, "Last key");
    lv_obj_set_height(left, LV_PCT(100));
    lv_obj_set_flex_grow(left, 2);
    app.lbl_key = lv_label_create(left);
    lv_obj_set_style_text_font(app.lbl_key, app.font_big ? app.font_big : &lv_font_montserrat_32, 0);
    lv_label_set_text(app.lbl_key, "Press a key");
    app.lbl_detail = lv_label_create(left);
    lv_label_set_text(app.lbl_detail, "");
    lv_obj_t *t = lv_label_create(left);
    lv_label_set_text(t, "Raw");
    lv_obj_set_style_text_color(t, lv_palette_main(LV_PALETTE_AMBER), 0);
    app.lbl_raw = lv_label_create(left);
    lv_label_set_text(app.lbl_raw, "");
    app.lbl_stats = lv_label_create(left);
    lv_label_set_long_mode(app.lbl_stats, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(app.lbl_stats, LV_PCT(100));

    lv_obj_t *right = panel(row, "Event log (newest first)");
    lv_obj_set_height(right, LV_PCT(100));
    lv_obj_set_flex_grow(right, 3);
    app.table = lv_table_create(right);
    lv_obj_set_width(app.table, LV_PCT(100));
    lv_obj_set_flex_grow(app.table, 1);
    lv_table_set_column_count(app.table, 5);
    lv_obj_set_style_pad_all(app.table, 2 * app.scale, LV_PART_ITEMS);
    static const char *const heads[] = { "#", "Key", "Text", "Action", "Raw" };
    for (unsigned c = 0; c < 5; c++)
        lv_table_set_cell_value(app.table, 0, c, heads[c]);

    lv_obj_t *bottom = panel(scr, "Text input (keys not consumed by the hook reach this widget)");
    lv_obj_set_width(bottom, LV_PCT(100));
    lv_obj_set_height(bottom, LV_SIZE_CONTENT);
    app.textarea = lv_textarea_create(bottom);
    lv_obj_set_width(app.textarea, LV_PCT(100));
    lv_textarea_set_one_line(app.textarea, true);
    lv_textarea_set_placeholder_text(app.textarea, "Type here...");
    app.lbl_ime = lv_label_create(bottom);
    lv_obj_set_style_text_color(app.lbl_ime, lv_palette_lighten(LV_PALETTE_CYAN, 2), 0);
    app.lbl_sample = lv_label_create(bottom);
    lv_label_set_text(app.lbl_sample,
                      "Unifont: 漢字 直 骨 かな カナ ｶﾅ 한글 ㄅㄆㄇㄈ Ελληνικά Кириллица "
                      "€ ¥ ← → ① 𠀋 𡈽 𪚲");

    app.lbl_status = lv_label_create(scr);
    lv_obj_set_style_text_color(app.lbl_status, lv_palette_lighten(LV_PALETTE_GREEN, 2), 0);

    lv_group_t *g = lv_group_create();
    lv_group_add_obj(g, app.textarea);
    lv_group_set_default(g);
    lv_group_focus_obj(app.textarea);

    lv_indev_t *kbd = prime_indev_create(&app.keymap);
    lv_indev_set_group(kbd, g);
    prime_indev_set_hook(kbd, key_hook, NULL);

    lv_obj_t *cursor = NULL;
    if (strcmp(prime_platform_name(), "uefi") == 0) {
        cursor = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(cursor);
        lv_obj_set_size(cursor, 6 * app.scale, 6 * app.scale);
        lv_obj_set_style_bg_opa(cursor, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(cursor, lv_color_white(), 0);
        lv_obj_set_style_border_width(cursor, 1, 0);
        lv_obj_set_style_border_color(cursor, lv_color_black(), 0);
        lv_obj_set_clickable(cursor, false);
    }
    prime_platform_pointer_create(cursor);

    /* Split the table width between the columns (weights sum to 80). */
    static const int32_t weights[] = { 5, 18, 14, 20, 23 };
    lv_obj_update_layout(scr);
    int32_t tw = lv_obj_get_content_width(app.table) - 2;
    for (unsigned c = 0; c < 5; c++)
        lv_table_set_column_width(app.table, c, tw * weights[c] / 80);

    update_status();
    update_stats();
    update_ime();
}

int prime_app_main(void)
{
    load_config();
    load_ime();

    lv_display_t *disp = prime_platform_display_create(app.res_w, app.res_h);
    if (!disp) {
        prime_platform_log("no display available");
        return 1;
    }
    if (app.scale == 0)
        app.scale = lv_display_get_horizontal_resolution(disp) >= 1800 ? 2 : 1;

    lv_theme_t *th = lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE),
                                           lv_palette_main(LV_PALETTE_TEAL), true,
                                           &lv_font_montserrat_16);
    lv_display_set_theme(disp, th);

    if (!load_font(app.font_file) && strcmp(app.font_file, "fonts/unifont.bin") != 0)
        load_font("fonts/unifont.bin");

    build_ui(disp);
    if (app.font_big)
        lv_obj_set_style_text_font(app.lbl_key, app.font_big, 0);

    prime_platform_run();

    prime_client_close(app.ime);
    prime_unifont_destroy(app.font);
    prime_unifont_destroy(app.font_big);
    if (app.font_data)
        prime_platform_free_file(app.font_data);
    return 0;
}
