/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PRIME Notepad (plan.md §8): a plain-text editor that integrates the IME
 * (raw mode, M2) and renders the same text as Markdown (preview, M6).
 *
 *   Ctrl+N new          Ctrl+O open         Ctrl+S save    Ctrl+Shift+S save as
 *   Ctrl+F / F2 find    F3 / Shift+F3 next / previous      Ctrl+G go to line
 *   Ctrl+Z / Ctrl+Y undo / redo     Ctrl+X/C/V cut / copy / paste   Ctrl+A all
 *   Ctrl+P Markdown preview (read-only; Esc or Ctrl+P back to raw)
 *   F1 help    F4 keyboard inspector    F5 font region    Ctrl+Q quit
 *   F12 IME on/off, F11 next input method (default keymap)
 *
 * Usage: Notepad.efi [--size WxH] [--scale N] [FILE] (UEFI Shell), notepad [--size WxH] [FILE].
 * File paths are relative to EFI\PRIME\ unless they start with '\'.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime.h"
#include "display.h"
#include "prime_ime_ui.h"
#include "prime_markdown.h"
#include "prime_platform_lv.h"
#include "prime_textcodec.h"
#include "prime_textedit.h"
#include "prime_fontset.h"

typedef enum {
    DLG_NONE,
    DLG_OPEN,
    DLG_SAVE_AS,
    DLG_FIND,
    DLG_GOTO,
    DLG_CONFIRM,
    DLG_HELP,
} dialog_t;

typedef enum { AFTER_NONE, AFTER_NEW, AFTER_OPEN, AFTER_QUIT } after_t;

static struct {
    /* configuration */
    prime_keymap_t keymap;
    prime_layout_t layout;
    char layout_file[64];
    char firmware_layout[16];
    prime_font_config_t font_cfg;
    notepad_options_t options;
    prime_fontset_t *saved_fonts;
    lv_obj_t *top_bar, *status_bar, *dlg_box, *cursor;
    int scale;
    unsigned tab_width;
    bool line_numbers;

    prime_fontset_t *fonts;
    const lv_font_t *font; /* PRIME_FONT_UI of fonts */
    int font_choice;       /* PRIME_FONT_CHOICE_*, or a region (F5) */

    lv_obj_t *title;
    lv_obj_t *display_button;
    lv_obj_t *editor;
    lv_obj_t *preview;
    lv_obj_t *inspector;
    lv_obj_t *inspector_bar;
    lv_obj_t *status_left;
    lv_obj_t *status_right;
    prime_ime_ui_t *ime;

    char path[256]; /* "" = untitled */
    prime_text_format_t fmt;
    char find[256];
    char message[256];
    bool inspector_on;
    bool preview_on;

    dialog_t dlg;
    after_t after;
    lv_obj_t *dlg_overlay;
    lv_obj_t *dlg_title;
    lv_obj_t *dlg_input;
    lv_obj_t *dlg_hint;
} app;

static void update_status(void);
static void scale_layout(void);

/* --------------------------------------------------------------- config --- */

static bool parse_bool(const char *v, bool def)
{
    if (!strcmp(v, "true") || !strcmp(v, "yes") || !strcmp(v, "on") || !strcmp(v, "1"))
        return true;
    if (!strcmp(v, "false") || !strcmp(v, "no") || !strcmp(v, "off") || !strcmp(v, "0"))
        return false;
    return def;
}

static bool config_cb(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                      unsigned line)
{
    char v[128];
    size_t n = value.len < sizeof(v) - 1 ? value.len : sizeof(v) - 1;

    (void)user;
    (void)line;
    memcpy(v, value.ptr, n);
    v[n] = '\0';
    if (prime_span_eq(section, "display") && prime_span_eq(key, "resolution")) {
        if (value.len && (value.len != n ||
                          !notepad_parse_size(v, &app.options.width, &app.options.height)))
            prime_platform_log("Invalid display resolution");
    } else if (prime_span_eq(section, "display") && prime_span_eq(key, "scale")) {
        if (value.len == 1 && v[0] >= '0' && v[0] <= '8')
            app.options.scale = v[0] > '4' ? 4 : v[0] - '0';
    } else if (prime_span_eq(section, "font")) {
        if (!prime_font_config_set(&app.font_cfg, key, value))
            prime_platform_log("[font] %.*s: invalid setting", (int)key.len, key.ptr);
    } else if (prime_span_eq(section, "keyboard") && prime_span_eq(key, "layout") && n) {
        snprintf(app.layout_file, sizeof(app.layout_file), "layouts/%s.ini", v);
    } else if (prime_span_eq(section, "keyboard") && prime_span_eq(key, "firmware_layout")) {
        snprintf(app.firmware_layout, sizeof(app.firmware_layout), "%s", v);
    } else if (prime_span_eq(section, "editor") && prime_span_eq(key, "tab_width")) {
        long t = strtol(v, NULL, 10);
        if (t >= 1 && t <= 16)
            app.tab_width = (unsigned)t;
    } else if (prime_span_eq(section, "editor") && prime_span_eq(key, "line_numbers")) {
        app.line_numbers = parse_bool(v, app.line_numbers);
    }
    return true;
}

static void read_ini(const char *file)
{
    void *data;
    size_t size;
    unsigned bad = 0;
    prime_status_t st = prime_platform_read_file(file, &data, &size);
    if (st == PRIME_E_NOT_FOUND && !strcmp(file, "notepad.ini"))
        st = prime_platform_read_file("notepad.ini.tmp", &data, &size);
    if (st != PRIME_OK)
        return;
    if (prime_ini_parse(data, size, config_cb, NULL, &bad) != PRIME_OK)
        prime_platform_log("%s: syntax error at line %u", file, bad);
    prime_platform_free_file(data);
}

static void load_config(void)
{
    snprintf(app.layout_file, sizeof(app.layout_file), "layouts/ansi.ini");
    prime_font_config_init(&app.font_cfg);
    app.font_choice = PRIME_FONT_CHOICE_AUTO;
    app.tab_width = 4;
    app.line_numbers = true;
    read_ini("prime.ini");
    read_ini("notepad.ini");

    prime_platform_load_keyboard(app.layout_file, app.firmware_layout, &app.keymap, &app.layout);
}

/* ----------------------------------------------------------------- font --- */

/* Editor and UI, and the Markdown preview. */
static const unsigned font_roles =
    PRIME_FONT_ROLE_BIT(PRIME_FONT_UI) | PRIME_FONT_ROLE_BIT(PRIME_FONT_TEXT) |
    PRIME_FONT_ROLE_BIT(PRIME_FONT_BOLD) | PRIME_FONT_ROLE_BIT(PRIME_FONT_H1) |
    PRIME_FONT_ROLE_BIT(PRIME_FONT_H2);

static void apply_preview_fonts(void)
{
    if (!app.preview || !app.fonts)
        return;
    const prime_fontset_t *s = app.fonts;
    prime_markdown_fonts_t f = {
        prime_fontset_get(s, PRIME_FONT_TEXT), prime_fontset_get(s, PRIME_FONT_BOLD),
        prime_fontset_get(s, PRIME_FONT_H1),   prime_fontset_get(s, PRIME_FONT_H2),
        prime_fontset_get(s, PRIME_FONT_UI),
    };
    prime_markdown_set_fonts(app.preview, &f);
}

/* Language of the current input method: the "auto" font region (plan.md §9.2). */
static const char *ime_language(void)
{
    prime_method_info_t info = { 0 };
    if (app.ime)
        prime_ime_ui_method_info(app.ime, &info);
    return info.language;
}

static prime_fontset_t *create_fonts(int scale)
{
    return prime_fontset_create_choice(&app.font_cfg, (unsigned)scale, app.font_choice,
                                       ime_language(), font_roles);
}

static void use_fonts(prime_fontset_t *s)
{
    app.fonts = s;
    app.font = prime_fontset_get(s, PRIME_FONT_UI);
    lv_obj_set_style_text_font(lv_screen_active(), app.font, 0);
    lv_obj_set_style_text_font(lv_layer_top(), app.font, 0);
    if (app.editor)
        scale_layout();
    if (app.ime)
        prime_ime_ui_set_font(app.ime, app.font);
    apply_preview_fonts();
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
}

/* Release old glyphs only after repainting with the new set. */
static void load_fonts(void)
{
    prime_fontset_t *s = create_fonts(app.scale);
    if (s) {
        prime_fontset_t *old = app.fonts;
        use_fonts(s);
        prime_fontset_destroy(old);
    }
}

static bool fonts_stale(void)
{
    return app.fonts &&
           !prime_fontset_is_choice(app.fonts, &app.font_cfg, app.font_choice, ime_language());
}

static void reload_fonts_cb(void *user)
{
    (void)user;
    if (fonts_stale())
        load_fonts();
}

/* ------------------------------------------------------------ messages --- */

static void message(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void message(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(app.message, sizeof(app.message), fmt, ap);
    va_end(ap);
    prime_platform_log("notepad: %s", app.message);
    update_status();
}

static const char *base_name(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\')
            b = p + 1;
    }
    return b;
}

static void update_title(void)
{
    bool mod = prime_textedit_modified(app.editor);
    if (app.display_button && lv_display_get_horizontal_resolution(lv_display_get_default()) <
                               24 * lv_font_get_line_height(app.font)) {
        lv_label_set_text_fmt(app.title, "%s%s", mod ? "* " : "",
                              app.path[0] ? base_name(app.path) : "untitled");
        return;
    }
    lv_label_set_text_fmt(app.title, "PRIME Notepad  —  %s%s%s", app.path[0] ? app.path : "untitled",
                          mod ? " *" : "", app.preview_on ? "   [Markdown preview]" : "");
}

static void update_status(void)
{
    size_t line, col;
    char toggle[48], next[48];

    if (!app.status_left)
        return;
    prime_textedit_get_line_col(app.editor, &line, &col);
    bool msg = app.message[0] != '\0';
    int32_t width = lv_display_get_horizontal_resolution(lv_display_get_default());
    bool compact = width < 30 * lv_font_get_line_height(app.font);
    if (compact && msg)
        lv_label_set_text(app.status_left, app.message);
    else if (compact && !app.preview_on)
        lv_label_set_text_fmt(app.status_left, "Ln %u Col %u", (unsigned)line + 1, (unsigned)col + 1);
    else if (app.preview_on)
        lv_label_set_text_fmt(app.status_left, "Preview   %s %s   %s",
                              prime_text_encoding_name(app.fmt.encoding), app.fmt.crlf ? "CRLF" : "LF",
                              msg ? app.message : "Ctrl+P / Esc: edit   F1: help");
    else
        lv_label_set_text_fmt(app.status_left, "Ln %u, Col %u   %s %s   %s", (unsigned)line + 1,
                              (unsigned)col + 1, prime_text_encoding_name(app.fmt.encoding),
                              app.fmt.crlf ? "CRLF" : "LF", msg ? app.message : "F1: help");

    prime_keymap_describe(&app.keymap, PRIME_ACTION_IME_TOGGLE, toggle, sizeof(toggle));
    prime_keymap_describe(&app.keymap, PRIME_ACTION_METHOD_NEXT, next, sizeof(next));
    prime_method_info_t info = { 0 };
    prime_state_t st = { 0 };
    if (app.ime) {
        prime_ime_ui_method_info(app.ime, &info);
        prime_ime_ui_get_state(app.ime, &st);
    }
    const char *punct = st.enabled && st.has_punct ? (st.ascii_punct ? " [,.]" : " [，。]") : "";
    if (compact)
        lv_label_set_text_fmt(app.status_right, "%s%s", st.enabled && info.id ? info.indicator : "A",
                              punct);
    else if (!app.ime || !info.id)
        lv_label_set_text_fmt(app.status_right, "IME: no input method   %s", toggle);
    else
        lv_label_set_text_fmt(app.status_right, "%s %s%s   %s: %s   %s: next",
                              st.enabled ? info.indicator : "A", info.name, punct, toggle,
                              st.enabled ? "ON" : "OFF", next);
    update_title();
}

static void status_timer_cb(lv_timer_t *t)
{
    (void)t;
    update_status();
}

/* --------------------------------------------------- keyboard inspector --- */

static void update_inspector(const prime_key_event_t *ev)
{
    char key[64];
    if (!app.inspector_on)
        return;
    prime_key_format((prime_key_t)ev->key, ev->code, ev->mods & PRIME_MOD_MATCH_MASK, key,
                     sizeof(key));
    lv_label_set_text_fmt(app.inspector,
                          "Key %s   text U+%04X   mods 0x%04X%s   action %s   raw scan 0x%X "
                          "char 0x%X shift 0x%08X toggle 0x%02X",
                          key, (unsigned)ev->text, (unsigned)ev->mods,
                          ev->mods & PRIME_MOD_UNKNOWN ? " (unknown)" : "",
                          ev->action ? prime_action_name((prime_action_t)ev->action) : "-",
                          (unsigned)ev->raw_scan, (unsigned)ev->raw_char, (unsigned)ev->raw_shift,
                          (unsigned)ev->raw_toggle);
}

/* -------------------------------------------------------------- preview --- */

/* Render the editor's text; scroll to the block at the caret. */
static bool refresh_preview(void)
{
    size_t len;
    char *text = prime_textedit_get_text(app.editor, &len);
    if (!text) {
        message("Out of memory");
        return false;
    }
    prime_status_t st = prime_markdown_set_text(app.preview, text, len);
    free(text);
    if (st != PRIME_OK) {
        message("Cannot render the preview (error %d)", st);
        return false;
    }
    prime_markdown_scroll_to_source(app.preview, prime_textedit_get_cursor(app.editor));
    return true;
}

static bool set_target(lv_obj_t *te);

static bool set_preview(bool on)
{
    if (on == app.preview_on)
        return true;
    if (on) {
        /* A composition is committed into the document first. */
        if (!set_target(NULL))
            return false;
        lv_obj_set_hidden(app.editor, true);
        lv_obj_set_hidden(app.preview, false);
        app.preview_on = true;
        uint32_t t0 = prime_platform_ticks_ms();
        if (!refresh_preview()) {
            set_preview(false);
            return false;
        }
        message("Markdown preview: %u blocks, %u ms",
                (unsigned)prime_markdown_block_count(app.preview),
                (unsigned)(prime_platform_ticks_ms() - t0));
    } else {
        lv_obj_set_hidden(app.preview, true);
        lv_obj_set_hidden(app.editor, false);
        app.preview_on = false;
        set_target(app.editor);
        update_status();
    }
    return true;
}

/* ----------------------------------------------------------------- files --- */

static bool valid_path(const char *path)
{
    if (strlen(path) < sizeof(app.path))
        return true;
    message("Path too long (maximum %u UTF-8 bytes)", (unsigned)sizeof(app.path) - 1);
    return false;
}

static bool load_file(const char *path)
{
    void *data;
    size_t size;
    if (!valid_path(path))
        return false;
    prime_status_t st = prime_platform_read_file(path, &data, &size);

    if (st == PRIME_E_NOT_FOUND) {
        prime_textedit_set_text(app.editor, "", 0);
        snprintf(app.path, sizeof(app.path), "%s", path);
        app.fmt.encoding = PRIME_ENC_UTF8;
        app.fmt.crlf = false;
        if (app.preview_on)
            refresh_preview();
        message("New file: %s", path);
        return true;
    }
    if (st != PRIME_OK) {
        message("Cannot open %s (error %d)", path, st);
        return false;
    }
    size_t len;
    prime_text_format_t fmt;
    uint32_t t0 = prime_platform_ticks_ms();
    char *text = prime_text_decode(data, size, &fmt, &len);
    prime_platform_free_file(data);
    if (!text) {
        message("Out of memory");
        return false;
    }
    bool loaded = prime_textedit_set_text(app.editor, text, len);
    free(text);
    if (!loaded) {
        message("Out of memory");
        return false;
    }
    app.fmt = fmt;
    snprintf(app.path, sizeof(app.path), "%s", path);
    if (app.preview_on)
        refresh_preview();
    message("Opened %s (%u bytes, %u lines, %u ms)", base_name(path), (unsigned)size,
            (unsigned)prime_textbuf_line_count(prime_textedit_buffer(app.editor)),
            (unsigned)(prime_platform_ticks_ms() - t0));
    return true;
}

static bool save_file(const char *path)
{
    size_t len, size;
    if (!valid_path(path))
        return false;
    char *text = prime_textedit_get_text(app.editor, &len);
    if (!text) {
        message("Out of memory");
        return false;
    }
    void *data = prime_text_encode(text, len, &app.fmt, &size);
    free(text);
    if (!data) {
        message("Out of memory");
        return false;
    }
    prime_status_t st = prime_platform_write_file(path, data, size);
    free(data);
    if (st != PRIME_OK) {
        message("Cannot save %s (error %d%s)", path, st,
                st == PRIME_E_IO ? ", read-only media?" : "");
        return false;
    }
    memmove(app.path, path, strlen(path) + 1);
    prime_textedit_mark_saved(app.editor);
    message("Saved %s (%u bytes)", base_name(app.path), (unsigned)size);
    return true;
}

static void new_file(void)
{
    prime_textedit_set_text(app.editor, "", 0);
    app.path[0] = '\0';
    app.fmt.encoding = PRIME_ENC_UTF8;
    app.fmt.crlf = false;
    if (app.preview_on)
        refresh_preview();
    message("New document");
}

/* --------------------------------------------------------------- dialogs --- */

static bool set_target(lv_obj_t *te)
{
    if (app.ime && !prime_ime_ui_set_target(app.ime, te)) {
        message("Out of memory committing composition");
        return false;
    }
    prime_textedit_set_active(app.editor, te == app.editor);
    if (app.dlg_input)
        prime_textedit_set_active(app.dlg_input, te == app.dlg_input);
    return true;
}

static bool close_dialog(void)
{
    if (!set_target(app.preview_on ? NULL : app.editor))
        return false;
    app.dlg = DLG_NONE;
    lv_obj_set_hidden(app.dlg_overlay, true);
    update_status();
    return true;
}

static void open_dialog(dialog_t kind, const char *title, const char *initial, const char *hint)
{
    bool input = kind != DLG_CONFIRM && kind != DLG_HELP;
    if (input && !prime_textedit_set_text(app.dlg_input, initial, strlen(initial))) {
        message("Out of memory");
        return;
    }
    if (!set_target(input ? app.dlg_input : NULL))
        return;
    app.dlg = kind;
    lv_label_set_text(app.dlg_title, title);
    lv_label_set_text(app.dlg_hint, hint);
    lv_obj_set_hidden(app.dlg_input, !input);
    lv_obj_set_hidden(app.dlg_overlay, false);
    lv_obj_move_foreground(app.dlg_overlay);
    if (input) {
        lv_obj_set_height(app.dlg_input, prime_textedit_line_height(app.dlg_input));
        prime_textedit_select_all(app.dlg_input);
    }
}

static void confirm(after_t after, const char *question)
{
    app.after = after;
    open_dialog(DLG_CONFIRM, question, "", "Y: discard changes      N / Esc: cancel");
}

static void do_after(after_t after)
{
    switch (after) {
    case AFTER_NEW:
        new_file();
        break;
    case AFTER_OPEN:
        open_dialog(DLG_OPEN, "Open file", app.path, "Enter: open      Esc: cancel      "
                    "(relative to EFI\\PRIME\\; a missing file is created on save)");
        break;
    case AFTER_QUIT:
        prime_platform_quit();
        break;
    default:
        break;
    }
}

/* Run an action, asking first if there are unsaved changes. */
static void guarded(after_t after)
{
    if (prime_textedit_modified(app.editor) || (app.ime && prime_ime_ui_composing(app.ime)))
        confirm(after, "The document has unsaved changes. Discard them?");
    else
        do_after(after);
}

static void window_close(void)
{
    if (app.dlg == DLG_CONFIRM && app.after == AFTER_QUIT)
        return;
    if (app.dlg != DLG_NONE && !close_dialog())
        return;
    guarded(AFTER_QUIT);
}

static void find_next(bool forward)
{
    if (!app.find[0]) {
        open_dialog(DLG_FIND, "Find", "", "Enter: find      Esc: cancel      F3 / Shift+F3: next / previous");
        return;
    }
    if (!prime_textedit_find(app.editor, app.find, strlen(app.find), forward))
        message("Not found: %s", app.find);
    else
        update_status();
}

static void dialog_ready_cb(lv_event_t *e)
{
    (void)e;
    size_t len;
    char *text = prime_textedit_get_text(app.dlg_input, &len);
    dialog_t kind = app.dlg;
    if (!text)
        return;
    if (!close_dialog()) {
        free(text);
        return;
    }
    switch (kind) {
    case DLG_OPEN:
        if (len)
            load_file(text);
        break;
    case DLG_SAVE_AS:
        if (len)
            save_file(text);
        break;
    case DLG_FIND:
        snprintf(app.find, sizeof(app.find), "%s", text);
        if (len)
            find_next(true);
        break;
    case DLG_GOTO: {
        long n = strtol(text, NULL, 10);
        if (n >= 1)
            prime_textedit_goto_line(app.editor, (size_t)n - 1);
        break;
    }
    default:
        break;
    }
    free(text);
    update_status();
}

static void show_help(void)
{
    char toggle[48], next[48], punct[48], buf[1600];
    prime_keymap_describe(&app.keymap, PRIME_ACTION_PUNCT_TOGGLE, punct, sizeof(punct));
    prime_keymap_describe(&app.keymap, PRIME_ACTION_IME_TOGGLE, toggle, sizeof(toggle));
    prime_keymap_describe(&app.keymap, PRIME_ACTION_METHOD_NEXT, next, sizeof(next));
    snprintf(buf, sizeof(buf),
             "PRIME Notepad %s\n\n"
             "Ctrl+N  new             Ctrl+O  open            Ctrl+S  save\n"
             "Ctrl+Shift+S  save as   Ctrl+Q  quit\n"
             "Ctrl+Z  undo            Ctrl+Y  redo            Ctrl+A  select all\n"
             "Ctrl+X  cut             Ctrl+C  copy            Ctrl+V  paste\n"
             "Ctrl+F / F2  find       F3 / Shift+F3  next / previous match\n"
#ifdef PRIME_PLATFORM_UEFI
             "Ctrl+R  display resolution and UI scale\n"
#endif
             "Ctrl+G  go to line      F4  keyboard inspector  F5  font region\n"
             "Shift+arrows  select    Ctrl+Left/Right  word   Ctrl+Home/End  document\n"
             "Ctrl+P  Markdown preview (read-only): arrows, PageUp/Down, Space and\n"
             "        Home/End scroll; Esc or Ctrl+P returns to the text\n\n"
             "IME:  %s  on / off      %s  next input method\n"
             "      %s  Chinese / ASCII punctuation\n"
             "      Space  convert / first candidate    1-9  choose    Enter  raw input\n"
             "      PageUp / PageDown  page             Esc  cancel\n"
             "      F6-F10  Japanese conversion keys (reserved)\n\n"
             "Files are relative to EFI\\PRIME\\ unless they start with \\.",
             PRIME_VERSION_STRING, toggle, next, punct);
    open_dialog(DLG_HELP, "Help", "", "");
    lv_label_set_text(app.dlg_hint, buf);
}

/* ------------------------------------------------------------------ keys --- */

static bool is_ctrl_char(const prime_key_event_t *ev, char c)
{
    return ev->key == PRIME_KEY_CHAR && ev->code == (uint32_t)c && (ev->mods & PRIME_MOD_CTRL) &&
           !(ev->mods & PRIME_MOD_ALT);
}

/* Shortcuts of the main window. Returns true if handled. */
static bool shortcut(const prime_key_event_t *ev)
{
    bool shift = ev->mods & PRIME_MOD_SHIFT;

    if (is_ctrl_char(ev, 'n')) {
        guarded(AFTER_NEW);
    } else if (is_ctrl_char(ev, 'o')) {
        guarded(AFTER_OPEN);
    } else if (is_ctrl_char(ev, 's')) {
        if (shift || !app.path[0])
            open_dialog(DLG_SAVE_AS, "Save as", app.path[0] ? app.path : "untitled.txt",
                        "Enter: save      Esc: cancel      (relative to EFI\\PRIME\\)");
        else
            save_file(app.path);
    } else if (is_ctrl_char(ev, 'q')) {
        guarded(AFTER_QUIT);
    } else if (is_ctrl_char(ev, 'f') || ev->key == PRIME_KEY_F2) {
        open_dialog(DLG_FIND, "Find", app.find, "Enter: find      Esc: cancel      F3 / Shift+F3: next / previous");
    } else if (is_ctrl_char(ev, 'g')) {
        open_dialog(DLG_GOTO, "Go to line", "", "Enter: go      Esc: cancel");
    } else if (ev->key == PRIME_KEY_F1) {
        show_help();
    } else if (ev->key == PRIME_KEY_F3) {
        find_next(!shift);
    } else if (ev->key == PRIME_KEY_F4) {
        app.inspector_on = !app.inspector_on;
        lv_obj_set_hidden(app.inspector_bar, !app.inspector_on);
        lv_label_set_text(app.inspector, "Keyboard inspector: press a key");
    } else if (ev->key == PRIME_KEY_F5) {
        app.font_choice = prime_font_choice_next(&app.font_cfg, app.font_choice);
        load_fonts();
        message("Font (%s): %s, %u ms", app.font_choice == PRIME_FONT_CHOICE_AUTO ? "auto"
                                 : app.font_choice == PRIME_FONT_CHOICE_UNIFONT
                                     ? "Unifont"
                                     : prime_font_region_name((prime_font_region_t)app.font_choice),
                prime_fontset_describe(app.fonts), (unsigned)prime_fontset_load_ms(app.fonts));
    } else {
        return false;
    }
    return true;
}

static bool key_hook(void *user, const prime_key_event_t *ev)
{
    (void)user;
    if (ev->key == PRIME_KEY_MODIFIER || (ev->flags & PRIME_KEYF_PARTIAL))
        return true;
    if (notepad_display_key(ev))
        return true;
    /* Keep the IME target and the live composition throughout a trial. */
    if (app.dlg == DLG_NONE && !ev->action && is_ctrl_char(ev, 'r') &&
        !strcmp(prime_platform_name(), "uefi")) {
        notepad_display_open(app.options.scale);
        return true;
    }
    update_inspector(ev);
    app.message[0] = '\0'; /* messages stay until the next key */

    if (app.dlg == DLG_HELP) {
        if (ev->key == PRIME_KEY_ESCAPE || ev->key == PRIME_KEY_ENTER || ev->key == PRIME_KEY_F1)
            close_dialog();
        return true;
    }
    if (app.dlg == DLG_CONFIRM) {
        uint32_t c = ev->key == PRIME_KEY_CHAR ? ev->code : 0;
        if (c == 'y' || ev->key == PRIME_KEY_ENTER) {
            after_t after = app.after;
            if (close_dialog())
                do_after(after);
        } else if (c == 'n' || ev->key == PRIME_KEY_ESCAPE) {
            close_dialog();
        }
        return true;
    }

    /* Before the IME: showing the preview commits the composition. */
    if (app.dlg == DLG_NONE && !ev->action && is_ctrl_char(ev, 'p')) {
        set_preview(!app.preview_on);
        update_status();
        return true;
    }
    if (app.preview_on && app.dlg == DLG_NONE) {
        bool edit_cmd = is_ctrl_char(ev, 'f') || is_ctrl_char(ev, 'g') ||
                        ev->key == PRIME_KEY_F2 || ev->key == PRIME_KEY_F3;
        if (ev->action == PRIME_ACTION_IME_TOGGLE || ev->action == PRIME_ACTION_METHOD_NEXT ||
            ev->action == PRIME_ACTION_PUNCT_TOGGLE) {
            if (app.ime)
                prime_ime_ui_key(app.ime, ev);
        } else if (ev->key == PRIME_KEY_ESCAPE) {
            set_preview(false);
        } else if (prime_markdown_handle_key(app.preview, ev)) {
            /* scrolled */
        } else if (edit_cmd) {
            /* Find and go to line work on the text. */
            if (set_preview(false))
                shortcut(ev);
        } else if (!shortcut(ev) && (ev->text || ev->key == PRIME_KEY_ENTER ||
                                     ev->key == PRIME_KEY_BACKSPACE || ev->key == PRIME_KEY_DELETE)) {
            message("The preview is read-only. Ctrl+P / Esc: edit");
        }
        update_status();
        return true;
    }

    /* The IME first: it consumes keys only while composing (and its own
     * toggle / method keys). */
    if (app.ime && app.dlg == DLG_NONE && !ev->action && is_ctrl_char(ev, 's')) {
        /* Resolve preedit as Enter would before Save or Save As. */
        if (!prime_ime_ui_commit(app.ime)) {
            message("Out of memory saving composition");
            return true;
        }
    }
    if (app.ime && prime_ime_ui_key(app.ime, ev)) {
        update_status();
        return true;
    }

    if (app.dlg != DLG_NONE) {
        if (ev->key == PRIME_KEY_ESCAPE)
            close_dialog();
        else
            prime_textedit_handle_key(app.dlg_input, ev);
        return true;
    }

    if (!shortcut(ev))
        prime_textedit_handle_key(app.editor, ev);
    update_status();
    return true; /* nothing goes to LVGL's own key handling */
}

/* -------------------------------------------------------------------- UI --- */

static void editor_changed_cb(lv_event_t *e)
{
    (void)e;
    update_status();
}

static void ime_state_cb(void *user)
{
    (void)user;
    update_status();
    /* A method of another language may want other glyph shapes; switch
     * fonts outside the IME's key handling. */
    if (fonts_stale())
        lv_async_call(reload_fonts_cb, NULL);
}

static lv_obj_t *bar(lv_obj_t *parent)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1b1f27), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(b, false);
    return b;
}

static void build_dialog(void)
{
    app.dlg_overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(app.dlg_overlay);
    lv_obj_set_size(app.dlg_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(app.dlg_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(app.dlg_overlay, LV_OPA_40, 0);
    lv_obj_set_scrollable(app.dlg_overlay, false); /* clickable: blocks the editor */

    lv_obj_t *box = app.dlg_box = lv_obj_create(app.dlg_overlay);
    lv_obj_set_width(box, LV_PCT(70));
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_center(box);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(box, false);

    app.dlg_title = lv_label_create(box);
    lv_obj_set_style_text_color(app.dlg_title, lv_palette_main(LV_PALETTE_AMBER), 0);
    app.dlg_input = prime_textedit_create(box);
    prime_textedit_set_single_line(app.dlg_input, true);
    lv_obj_set_width(app.dlg_input, LV_PCT(100));
    lv_obj_add_event_cb(app.dlg_input, dialog_ready_cb, LV_EVENT_READY, NULL);
    app.dlg_hint = lv_label_create(box);
    lv_obj_set_style_text_color(app.dlg_hint, lv_palette_lighten(LV_PALETTE_GREY, 1), 0);
    lv_obj_set_hidden(app.dlg_overlay, true);
}

static void scale_layout(void)
{
    int u = app.scale;
    lv_obj_t *bars[] = { app.top_bar, app.inspector_bar, app.status_bar };
    for (unsigned i = 0; i < 3; i++) {
        /* A wrapping status message must never push the editor off screen. */
        lv_obj_set_height(bars[i], lv_font_get_line_height(app.font) + 4 * u);
        lv_obj_set_style_pad_hor(bars[i], 6 * u, 0);
        lv_obj_set_style_pad_ver(bars[i], 2 * u, 0);
    }
    if (app.display_button) {
        lv_display_t *disp = lv_display_get_default();
        int w = lv_display_get_horizontal_resolution(disp);
        int h = lv_display_get_vertical_resolution(disp);
        if (w < 24 * lv_font_get_line_height(app.font))
            lv_label_set_text(app.display_button, " Ctrl+R ");
        else
            lv_label_set_text_fmt(app.display_button, " %dx%d  Ctrl+R ", w, h);
    }
    lv_obj_set_style_pad_all(app.editor, 4 * u, 0);
    lv_obj_set_style_pad_hor(app.preview, 12 * u, 0);
    lv_obj_set_style_pad_ver(app.preview, 8 * u, 0);
    lv_obj_set_style_pad_all(app.dlg_box, 8 * u, 0);
    lv_obj_set_style_pad_row(app.dlg_box, 6 * u, 0);
    lv_obj_set_style_pad_all(app.dlg_input, 2 * u, 0);
    if (app.cursor)
        lv_obj_set_size(app.cursor, 6 * u, 6 * u);
}

bool notepad_resize(int index, int scale, bool revert)
{
    const prime_display_mode_t *modes;
    int current;
    int count = prime_platform_display_modes(&modes, &current);
    if (index < 0 || index >= count)
        return false;
    int u = notepad_scale(scale, modes[index].width);
    prime_fontset_t *fonts = revert ? app.saved_fonts : NULL;
    if (!revert && u != app.scale) {
        fonts = create_fonts(u);
        if (!fonts)
            return false;
    }
    if (current != index && !prime_platform_display_switch(index)) {
        if (!revert)
            prime_fontset_destroy(fonts);
        return false;
    }
    app.scale = u;
    if (fonts) {
        app.saved_fonts = app.fonts;
        use_fonts(fonts);
    } else {
        scale_layout();
    }
    update_status();
    lv_obj_update_layout(lv_screen_active());
    if (app.ime)
        prime_ime_ui_set_font(app.ime, app.font);
    return true;
}

void notepad_display_done(int scale, const char *status)
{
    app.options.scale = scale;
    prime_fontset_destroy(app.saved_fonts);
    app.saved_fonts = NULL;
    if (*status)
        message("%s", status);
}

static void display_clicked(lv_event_t *e)
{
    (void)e;
    if (app.dlg == DLG_NONE)
        notepad_display_open(app.options.scale);
}

static void build_ui(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_pad_row(scr, 0, 0);
    lv_obj_set_scrollable(scr, false);

    lv_obj_t *top = app.top_bar = bar(scr);
    app.title = lv_label_create(top);
    lv_obj_set_style_text_color(app.title, lv_palette_lighten(LV_PALETTE_BLUE, 2), 0);

    if (!strcmp(prime_platform_name(), "uefi")) {
        lv_obj_set_flex_grow(app.title, 1);
        lv_label_set_long_mode(app.title, LV_LABEL_LONG_MODE_CLIP);
        app.display_button = lv_label_create(top);
        lv_obj_set_style_bg_color(app.display_button, lv_color_hex(0x283d55), 0);
        lv_obj_set_style_bg_opa(app.display_button, LV_OPA_COVER, 0);
        lv_obj_set_style_text_color(app.display_button, lv_color_hex(0xaddaff), 0);
        lv_obj_set_clickable(app.display_button, true);
        lv_obj_add_event_cb(app.display_button, display_clicked, LV_EVENT_CLICKED, NULL);
    }

    app.editor = prime_textedit_create(scr);
    lv_obj_set_width(app.editor, LV_PCT(100));
    lv_obj_set_flex_grow(app.editor, 1);
    lv_obj_set_style_radius(app.editor, 0, 0);
    lv_obj_set_style_border_width(app.editor, 0, 0);
    lv_obj_set_style_bg_color(app.editor, lv_color_hex(0x111318), 0);
    lv_obj_set_style_text_color(app.editor, lv_color_hex(0xe6e6e6), 0);
    prime_textedit_set_line_numbers(app.editor, app.line_numbers);
    prime_textedit_set_tab_width(app.editor, app.tab_width);
    lv_obj_add_event_cb(app.editor, editor_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    app.preview = prime_markdown_create(scr);
    lv_obj_set_width(app.preview, LV_PCT(100));
    lv_obj_set_flex_grow(app.preview, 1);
    lv_obj_set_style_radius(app.preview, 0, 0);
    lv_obj_set_style_border_width(app.preview, 0, 0);
    lv_obj_set_style_bg_color(app.preview, lv_color_hex(0x111318), 0);
    lv_obj_set_style_text_color(app.preview, lv_color_hex(0xe6e6e6), 0);
    lv_obj_set_hidden(app.preview, true);
    apply_preview_fonts();

    app.inspector_bar = bar(scr);
    app.inspector = lv_label_create(app.inspector_bar);
    lv_obj_set_style_text_color(app.inspector, lv_palette_lighten(LV_PALETTE_CYAN, 2), 0);
    lv_obj_set_hidden(app.inspector_bar, true);

    lv_obj_t *st = app.status_bar = bar(scr);
    app.status_left = lv_label_create(st);
    lv_obj_set_flex_grow(app.status_left, 1);
    lv_label_set_long_mode(app.status_left, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_color(app.status_left, lv_palette_lighten(LV_PALETTE_GREY, 2), 0);
    app.status_right = lv_label_create(st);
    lv_obj_set_style_text_color(app.status_right, lv_palette_lighten(LV_PALETTE_GREEN, 2), 0);

    build_dialog();

    lv_obj_t *cursor = NULL;
    if (strcmp(prime_platform_name(), "uefi") == 0) {
        cursor = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(cursor);
        lv_obj_set_style_bg_opa(cursor, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(cursor, lv_color_white(), 0);
        lv_obj_set_style_border_width(cursor, 1, 0);
        lv_obj_set_style_border_color(cursor, lv_color_black(), 0);
        lv_obj_set_clickable(cursor, false);
    }
    app.cursor = cursor;
    scale_layout();
    prime_platform_pointer_create(cursor);

    lv_indev_t *kbd = prime_indev_create(&app.keymap);
    prime_indev_set_hook(kbd, key_hook, NULL);
    lv_timer_create(status_timer_cb, 1000, NULL);
}

int prime_app_main(void)
{
    load_config();

    const char *args[16];
    unsigned argc = prime_platform_arg_count();
    if (argc > sizeof(args) / sizeof(args[0]))
        return 1;
    for (unsigned i = 0; i < argc; i++)
        args[i] = prime_platform_arg(i);
    if (!notepad_parse_args(&app.options, argc, args)) {
        prime_platform_log("Usage: Notepad.efi [--size WxH] [--scale 0..4] [FILE] | --list-modes");
        return 1;
    }
    if (app.options.list)
        return notepad_list_modes();

    lv_display_t *disp = prime_platform_display_create(app.options.width, app.options.height);
    if (!disp) {
        prime_platform_log("no display available");
        return 1;
    }
    int32_t width = lv_display_get_horizontal_resolution(disp);
    int32_t height = lv_display_get_vertical_resolution(disp);
    app.scale = notepad_scale(app.options.scale, width);
    lv_theme_t *th = lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE),
                                           lv_palette_main(LV_PALETTE_TEAL), true,
                                           &lv_font_montserrat_16);
    lv_display_set_theme(disp, th);
    load_fonts();
    if (!app.fonts) {
        prime_platform_log("out of memory");
        return 1;
    }

    build_ui();
    app.ime = prime_ime_ui_create(app.font);
    if (app.ime)
        prime_ime_ui_set_state_cb(app.ime, ime_state_cb, NULL);
    /* The first method's language decides the "auto" region. */
    if (fonts_stale())
        load_fonts();
    set_target(app.editor);

    if (app.options.file)
        load_file(app.options.file);
    else
        message("IME methods loaded in %u ms. F1: help",
                app.ime ? (unsigned)prime_ime_ui_load_ms(app.ime) : 0u);
    if (app.options.width && (app.options.width != width || app.options.height != height) &&
        !strcmp(prime_platform_name(), "uefi"))
        message("Mode unavailable, using %dx%d", (int)width, (int)height);
    update_status();

    prime_platform_set_close_handler(window_close);
    prime_platform_run();
    prime_platform_set_close_handler(NULL);

    prime_ime_ui_destroy(app.ime);
    lv_obj_delete(app.preview);
    app.preview = NULL;
    prime_fontset_destroy(app.fonts);
    return 0;
}
