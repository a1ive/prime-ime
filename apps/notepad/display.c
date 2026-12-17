/* SPDX-License-Identifier: MPL-2.0 */
/* Notepad display settings. Only the platform layer knows GOP. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "display.h"
#include "prime_ini.h"

static int dimension(const char **s)
{
    int n = 0;
    while (**s >= '0' && **s <= '9') {
        n = n * 10 + (**s - '0');
        (*s)++;
        if (n > 16384)
            return 0;
    }
    return n;
}

bool notepad_parse_size(const char *s, int32_t *width, int32_t *height)
{
    int w = dimension(&s);
    if (!w || (*s != 'x' && *s != 'X'))
        return false;
    s++;
    int h = dimension(&s);
    if (!h || *s)
        return false;
    *width = w;
    *height = h;
    return true;
}

bool notepad_parse_args(notepad_options_t *opts, unsigned argc, const char *const *argv)
{
    bool flags = true;
    for (unsigned i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (flags && !strcmp(arg, "--")) {
            flags = false;
        } else if (flags && !strcmp(arg, "--size")) {
            if (++i >= argc || !notepad_parse_size(argv[i], &opts->width, &opts->height))
                return false;
        } else if (flags && !strcmp(arg, "--scale")) {
            if (++i >= argc || argv[i][0] < '0' || argv[i][0] > '4' || argv[i][1])
                return false;
            opts->scale = argv[i][0] - '0';
        } else if (flags && !strcmp(arg, "--list-modes")) {
            opts->list = true;
        } else if (opts->file || (flags && !strncmp(arg, "--", 2))) {
            return false;
        } else {
            opts->file = arg;
        }
    }
    return !opts->list || argc == 1;
}

int notepad_list_modes(void)
{
    int current;
    const prime_display_mode_t *modes;
    int count = prime_platform_display_modes(&modes, &current);
    prime_platform_log("GOP: %d usable resolutions (* current)", count);
    for (int i = 0; i < count; i++)
        prime_platform_log("%s %dx%d  (mode %u)", i == current ? "*" : " ",
                           (int)modes[i].width, (int)modes[i].height, modes[i].id);
    return count ? 0 : 1;
}

int notepad_scale(int scale, int32_t width)
{
    return scale ? scale : width >= 1800 ? 2 : 1;
}

/* Edit only the effective value spans, preserving comments, quoting, BOM,
 * line endings, other sections and earlier overrides. */
typedef struct {
    prime_span_t span;
    const char *name;
    char value[24];
} setting_t;

static bool locate_setting(void *user, prime_span_t section, prime_span_t key,
                           prime_span_t value, unsigned line)
{
    (void)line;
    setting_t *settings = user;
    if (prime_span_eq(section, "display"))
        for (int i = 0; i < 2; i++)
            if (prime_span_eq(key, settings[i].name))
                settings[i].span = value;
    return true;
}

prime_status_t notepad_save_display(const char *path, const prime_display_mode_t *mode, int scale)
{
    void *data = NULL;
    size_t size = 0;
    prime_status_t st = prime_platform_read_file(path, &data, &size);
    if (st == PRIME_E_NOT_FOUND) {
        /* replace_file recovers the previous complete temporary file before
         * writing. Use that same content as the basis for our edits. */
        char temp[512];
        if ((size_t)snprintf(temp, sizeof(temp), "%s.tmp", path) >= sizeof(temp))
            return PRIME_E_INVALID;
        st = prime_platform_read_file(temp, &data, &size);
    }
    if (st != PRIME_OK && st != PRIME_E_NOT_FOUND)
        return st;
    const char *src = data ? data : "";
    setting_t kv[2] = { { .name = "resolution" }, { .name = "scale" } };
    snprintf(kv[0].value, sizeof(kv[0].value), "%dx%d", (int)mode->width, (int)mode->height);
    snprintf(kv[1].value, sizeof(kv[1].value), "%d", scale);
    if (size > SIZE_MAX - 128 || memchr(src, 0, size) ||
        prime_ini_parse(src, size, locate_setting, kv, NULL) != PRIME_OK) {
        prime_platform_free_file(data);
        return PRIME_E_FORMAT;
    }
    if (kv[1].span.ptr && (!kv[0].span.ptr || kv[1].span.ptr < kv[0].span.ptr)) {
        setting_t tmp = kv[0];
        kv[0] = kv[1];
        kv[1] = tmp;
    }
    char *buf = malloc(size + 128);
    if (!buf) {
        prime_platform_free_file(data);
        return PRIME_E_NOMEM;
    }
    const char *p = src;
    size_t used = 0;
    int i = 0;
    for (; i < 2 && kv[i].span.ptr; i++) {
        size_t n = (size_t)(kv[i].span.ptr - p);
        memcpy(buf + used, p, n);
        used += n;
        n = strlen(kv[i].value);
        memcpy(buf + used, kv[i].value, n);
        used += n;
        p = kv[i].span.ptr + kv[i].span.len;
    }
    size_t tail = size - (size_t)(p - src);
    memcpy(buf + used, p, tail);
    used += tail;
    if (i < 2) {
        const char *nl = strstr(src, "\r\n") ? "\r\n" : "\n";
        used += (size_t)snprintf(buf + used, size + 128 - used, "%s[display]%s",
                                 size && src[size - 1] != '\n' ? nl : "", nl);
        for (; i < 2; i++)
            used += (size_t)snprintf(buf + used, size + 128 - used, "%s = %s%s",
                                     kv[i].name, kv[i].value, nl);
    }
    prime_platform_free_file(data);
    st = prime_platform_replace_file(path, buf, used);
    free(buf);
    return st;
}

/* The picker uses built-in fonts so a large document font or a trial
 * scale cannot hide the confirmation controls on small screens. */
enum { ROWS = 5, CONFIRM_MS = 10000 };
typedef enum { IDLE, APPLY, SAVE, KEEP, CANCEL } action_t;
static struct {
    const prime_display_mode_t *modes;
    int count, current, selected, first, scale, original_scale;
    bool trial, save;
    uint32_t started;
    int seconds;
    action_t pending;
    lv_timer_t *timer;
    lv_obj_t *overlay, *panel, *heading, *rows[ROWS], *prev, *next;
    lv_obj_t *minus, *plus, *scale_text, *hint, *apply, *save_btn, *cancel;
} picker;

static void highlight(lv_obj_t *obj, bool on)
{
    lv_obj_set_style_bg_color(obj, lv_color_hex(on ? 0x215f9e : 0x283242), 0);
}

static void update_choices(void)
{
    if (picker.selected < picker.first)
        picker.first = picker.selected;
    if (picker.selected >= picker.first + ROWS)
        picker.first = picker.selected - ROWS + 1;
    for (int r = 0; r < ROWS; r++) {
        int i = picker.first + r;
        lv_obj_t *row = picker.rows[r];
        lv_obj_set_hidden(row, i >= picker.count);
        if (i >= picker.count)
            continue;
        const prime_display_mode_t *m = &picker.modes[i];
        lv_label_set_text_fmt(row, "%dx%d%s", (int)m->width, (int)m->height,
                              i == picker.current ? "  *" : "");
        highlight(row, i == picker.selected);
    }
    lv_label_set_text_fmt(picker.heading, "Resolution   %d / %d    * current",
                          picker.selected + 1, picker.count);
    if (picker.scale)
        lv_label_set_text_fmt(picker.scale_text, "UI scale   %dx", picker.scale);
    else
        lv_label_set_text_fmt(picker.scale_text, "UI scale   Auto (%dx)",
                              notepad_scale(0, picker.modes[picker.selected].width));
}

static void move_selection(int delta)
{
    picker.selected += delta;
    if (picker.selected < 0)
        picker.selected = 0;
    if (picker.selected >= picker.count)
        picker.selected = picker.count - 1;
    update_choices();
}

static void adjust_scale(int delta)
{
    picker.scale = (picker.scale + delta + 5) % 5;
    update_choices();
}

static void clicked(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_current_target(e);
    if (picker.pending)
        return;
    if (obj == picker.cancel)
        picker.pending = CANCEL;
    else if (obj == picker.apply)
        picker.pending = picker.trial ? KEEP : APPLY;
    else if (obj == picker.save_btn)
        picker.pending = SAVE;
    else if (obj == picker.prev || obj == picker.next)
        move_selection(obj == picker.prev ? -ROWS : ROWS);
    else if (obj == picker.minus || obj == picker.plus)
        adjust_scale(obj == picker.minus ? -1 : 1);
    else
        for (int i = 0; i < ROWS; i++)
            if (obj == picker.rows[i])
                move_selection(picker.first + i - picker.selected);
}

/* Positions are in units of the built-in 16 px font. */
static lv_obj_t *control(const char *text, int x, int y, int w, int h, int unit, bool button)
{
    lv_obj_t *label = lv_label_create(picker.panel);
    lv_label_set_text(label, text);
    lv_obj_set_pos(label, x * unit, y * unit);
    lv_obj_set_size(label, w * unit, h * unit);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(label, (h - 18) * unit / 2, 0);
    if (button) {
        lv_obj_set_style_radius(label, 3 * unit, 0);
        lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
        highlight(label, false);
        lv_obj_set_clickable(label, true);
        lv_obj_add_event_cb(label, clicked, LV_EVENT_CLICKED, NULL);
    }
    return label;
}

static void build_panel(void)
{
    lv_display_t *disp = lv_display_get_default();
    int w = lv_display_get_horizontal_resolution(disp);
    int h = lv_display_get_vertical_resolution(disp);
    int u = w >= 1800 && h >= 760 ? 2 : 1;
    bool small = w < 440 || h < 380;
    int width = small ? 308 : 420;
    int step = small ? 24 : 38;
    int height = (picker.trial ? 3 : 9) * step + 12;
    lv_obj_move_foreground(picker.overlay);
    lv_obj_clean(picker.overlay);
    picker.panel = lv_obj_create(picker.overlay);
    lv_obj_remove_style_all(picker.panel);
    lv_obj_set_size(picker.panel, width * u, height * u);
    lv_obj_center(picker.panel);
    lv_obj_set_scrollable(picker.panel, false);
    lv_obj_set_style_bg_color(picker.panel, lv_color_hex(0x161e2a), 0);
    lv_obj_set_style_bg_opa(picker.panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(picker.panel, 6 * u, 0);
    lv_obj_set_style_text_color(picker.panel, lv_color_hex(0xecf3fa), 0);
    lv_obj_set_style_text_font(picker.panel,
                               u == 2 ? &lv_font_montserrat_32 : &lv_font_montserrat_16, 0);
    picker.heading = control("", 0, 6, width, step, u, false);
    lv_obj_set_style_text_color(picker.heading, lv_color_hex(0x91cdfd), 0);
    int bottom = height - 6 - step;
    if (!picker.trial) {
        for (int i = 0; i < ROWS; i++)
            picker.rows[i] = control("", 8, 6 + (i + 1) * step, width - 68, step - 2, u, true);
        picker.prev = control("PgUp", width - 56, 6 + step, 48, 2 * step - 2, u, true);
        picker.next = control("PgDn", width - 56, 6 + 4 * step, 48, 2 * step - 2, u, true);
        picker.minus = control("-", 8, 6 + 6 * step, 48, step - 2, u, true);
        picker.plus = control("+", width - 56, 6 + 6 * step, 48, step - 2, u, true);
        picker.scale_text = control("", 56, 6 + 6 * step, width - 112, step, u, false);
        picker.hint = control(small ? "Arrows: mode / scale" : "Up / Down: mode     Left / Right: scale",
                              0, bottom - step, width, step, u, false);
        int col = (width - 16) / 3;
        picker.apply = control("Apply", 8, bottom, col - 2, step - 2, u, true);
        picker.save_btn = control(small ? "Save (S)" : "Save (Ctrl+S)", 8 + col, bottom,
                                  col - 2, step - 2, u, true);
        picker.cancel = control("Cancel", 8 + 2 * col, bottom, col, step - 2, u, true);
        update_choices();
    } else {
        const prime_display_mode_t *m = &picker.modes[picker.selected];
        lv_label_set_text_fmt(picker.heading, "%dx%d    UI scale %dx", (int)m->width,
                              (int)m->height, notepad_scale(picker.scale, m->width));
        picker.hint = control("", 0, bottom - step, width, step, u, false);
        picker.apply = control(picker.save ? "Save (Enter)" : "Keep (Enter)", 8, bottom,
                               width / 2 - 10, step - 2, u, true);
        picker.cancel = control("Revert (Esc)", width / 2 + 2, bottom, width / 2 - 10,
                                step - 2, u, true);
    }
    highlight(picker.apply, true);
}

static void finish(bool keep, const char *message)
{
    if (keep && picker.save) {
        prime_status_t st = notepad_save_display("notepad.ini", &picker.modes[picker.selected],
                                                picker.scale);
        message = st == PRIME_OK ? "Saved display settings"
                                 : "Not saved to notepad.ini (session only)";
    }
    int scale = keep ? picker.scale : picker.original_scale;
    lv_obj_delete(picker.overlay);
    lv_timer_delete(picker.timer);
    memset(&picker, 0, sizeof(picker));
    notepad_display_done(scale, message);
}

/* Run outside input callbacks: changing mode recreates both pointer indevs. */
static void process_action(lv_timer_t *timer)
{
    (void)timer;
    action_t action = picker.pending;
    picker.pending = IDLE;
    if (picker.trial && prime_platform_ticks_ms() - picker.started >= CONFIRM_MS)
        action = CANCEL;
    if (action == CANCEL) {
        if (picker.trial && !notepad_resize(picker.current, picker.original_scale, true)) {
            /* The trial is still active. Keep its scale without saving. */
            picker.save = false;
            finish(true, "Cannot restore display mode");
        } else
            finish(false, picker.trial ? "Display reverted" : "");
        return;
    }
    if (action == KEEP) {
        finish(true, "Display applied");
        return;
    }
    if (action == APPLY || action == SAVE) {
        picker.save = action == SAVE;
        if (picker.current == picker.selected && picker.scale == picker.original_scale) {
            finish(true, "Display unchanged");
            return;
        }
        if (!notepad_resize(picker.selected, picker.scale, false)) {
            finish(false, "Cannot apply display mode");
            return;
        }
        picker.trial = true;
        build_panel();
        lv_label_set_text(picker.hint, "Reverting in 10 s");
        lv_refr_now(NULL);
        picker.started = prime_platform_ticks_ms();
    }
    if (picker.trial) {
        uint32_t elapsed = prime_platform_ticks_ms() - picker.started;
        int seconds = elapsed < CONFIRM_MS ? (int)(CONFIRM_MS - elapsed + 999) / 1000 : 0;
        if (seconds != picker.seconds) {
            lv_label_set_text_fmt(picker.hint, "Reverting in %d s", seconds);
            picker.seconds = seconds;
        }
    }
}

void notepad_display_open(int scale)
{
    if (picker.overlay)
        return;
    picker.count = prime_platform_display_modes(&picker.modes, &picker.current);
    if (picker.current < 0 || !picker.count) {
        notepad_display_done(scale, "No display modes available");
        return;
    }
    picker.selected = picker.current;
    picker.first = picker.current > 2 ? picker.current - 2 : 0;
    if (picker.first + ROWS > picker.count)
        picker.first = picker.count > ROWS ? picker.count - ROWS : 0;
    picker.original_scale = picker.scale = scale;
    picker.overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(picker.overlay);
    lv_obj_set_size(picker.overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(picker.overlay, false);
    lv_obj_set_style_bg_color(picker.overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(picker.overlay, LV_OPA_50, 0);
    build_panel();
    picker.timer = lv_timer_create(process_action, 50, NULL);
}

bool notepad_display_key(const prime_key_event_t *ev)
{
    if (!picker.overlay)
        return false;
    if (picker.pending) {
        if (ev->key == PRIME_KEY_ESCAPE)
            picker.pending = CANCEL;
        return true;
    }
    if (ev->key == PRIME_KEY_ESCAPE)
        picker.pending = CANCEL;
    else if (ev->key == PRIME_KEY_ENTER)
        picker.pending = picker.trial ? KEEP : APPLY;
    else if (!picker.trial) {
        switch (ev->key) {
        case PRIME_KEY_UP: move_selection(-1); break;
        case PRIME_KEY_DOWN: move_selection(1); break;
        case PRIME_KEY_PAGE_UP: move_selection(-ROWS); break;
        case PRIME_KEY_PAGE_DOWN: move_selection(ROWS); break;
        case PRIME_KEY_HOME: move_selection(-picker.count); break;
        case PRIME_KEY_END: move_selection(picker.count); break;
        case PRIME_KEY_LEFT: adjust_scale(-1); break;
        case PRIME_KEY_RIGHT: adjust_scale(1); break;
        case PRIME_KEY_CHAR:
            if (ev->code == 's')
                picker.pending = SAVE;
            break;
        default: break;
        }
    }
    return true;
}
