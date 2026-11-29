/* SPDX-License-Identifier: MPL-2.0 */
/* Platform-independent parts of the platform layer: log ring, main loop. */
#include <stdio.h>
#include <string.h>

#include "prime_platform_lv.h"
#include "prime_platform_internal.h"
#include "prime_utf8.h"

/* ------------------------------------------------------------------ log --- */

#define LOG_RING_SIZE 8192

static char log_ring[LOG_RING_SIZE];
static size_t log_head; /* next write position */
static size_t log_used;

static void ring_append(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        log_ring[log_head] = s[i];
        log_head = (log_head + 1) % LOG_RING_SIZE;
    }
    log_used = log_used + n > LOG_RING_SIZE ? LOG_RING_SIZE : log_used + n;
}

void prime_platform_vlog(const char *fmt, va_list ap)
{
    char line[512];
    int n = vsnprintf(line, sizeof(line) - 1, fmt, ap);

    if (n < 0)
        return;
    if ((size_t)n > sizeof(line) - 2)
        n = (int)sizeof(line) - 2;
    if (n == 0 || line[n - 1] != '\n') {
        line[n++] = '\n';
        line[n] = '\0';
    }
    ring_append(line, (size_t)n);
    prime_platform_log_sink(line, (size_t)n);
}

void prime_platform_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    prime_platform_vlog(fmt, ap);
    va_end(ap);
}

size_t prime_platform_log_tail(char *buf, size_t size)
{
    if (size == 0)
        return 0;
    size_t n = log_used < size - 1 ? log_used : size - 1;
    size_t start = (log_head + LOG_RING_SIZE - n) % LOG_RING_SIZE;
    for (size_t i = 0; i < n; i++)
        buf[i] = log_ring[(start + i) % LOG_RING_SIZE];
    buf[n] = '\0';
    return n;
}

static void lv_log_cb(lv_log_level_t level, const char *buf)
{
    (void)level;
    prime_platform_log("%s", buf);
}

/* ---------------------------------------------------------- LVGL glue --- */

void prime_lv_assert_failed(const char *file, int line)
{
    prime_platform_log("LVGL assertion failed at %s:%d", file, line);
    prime_platform_fatal("LVGL assertion failed");
}

void prime_platform_lv_setup(void)
{
    lv_tick_set_cb(prime_platform_ticks_ms);
    lv_log_register_print_cb(lv_log_cb);
}

/* ------------------------------------------------------------ keyboard --- */

static bool has_keys(const prime_layout_t *l)
{
    for (unsigned u = 0; u < PRIME_LAYOUT_KEYS; u++) {
        if (l->keys[u].flags & PRIME_LAYOUT_KEY_DEFINED)
            return true;
    }
    return false;
}

void prime_platform_load_keyboard(const char *path, const char *firmware, prime_keymap_t *km,
                                  prime_layout_t *layout)
{
    void *data;
    size_t size;
    prime_firmware_layout_t fw = PRIME_FIRMWARE_LAYOUT_AUTO;

    if (prime_platform_read_file(path, &data, &size) == PRIME_OK) {
        if (prime_keymap_load_ini(km, data, size, prime_platform_name()) != PRIME_OK)
            prime_platform_log("%s: %u bad keymap entries (first at line %u)", path, km->errors,
                               km->first_error_line);
        if (prime_layout_load_ini(layout, data, size) != PRIME_OK)
            prime_platform_log("%s: %u bad [keys] / [compose] entries (first at line %u)", path,
                               layout->errors, layout->first_error_line);
        prime_platform_free_file(data);
    } else {
        prime_platform_log("%s not found, using the built-in US layout", path);
        prime_keymap_load_default(km, prime_platform_name());
        prime_layout_load_default(layout);
    }

    if (firmware && strcmp(firmware, "us") == 0)
        fw = PRIME_FIRMWARE_LAYOUT_US;
    else if (firmware && strcmp(firmware, "off") == 0)
        fw = PRIME_FIRMWARE_LAYOUT_OFF;
    else if (firmware && firmware[0] && strcmp(firmware, "auto") != 0)
        prime_platform_log("firmware_layout = %s: expected auto, us or off", firmware);

    /* A layout file without [keys] (an older one) leaves characters alone. */
    prime_platform_set_keyboard_layout(has_keys(layout) ? layout : NULL, fw);

    const prime_layout_t *fwl = prime_platform_firmware_layout();
    if (fwl && has_keys(layout)) {
        uint32_t lost[16];
        char text[96];
        size_t n = prime_layout_unreachable(fwl, layout, lost, 16), len = 0;
        for (size_t i = 0; i < n && len + 5 < sizeof(text); i++) {
            len += prime_utf8_encode(lost[i], text + len);
            text[len++] = ' ';
        }
        text[len] = '\0';
        prime_platform_log("keyboard: %s, firmware layout %s%s%s",
                           layout->name[0] ? layout->name : path,
                           prime_platform_firmware_layout_name(),
                           n ? "; cannot type: " : "", text);
    }
}

/* ----------------------------------------------------------- main loop --- */

static bool quit_requested;
static void (*close_handler)(void);

void prime_platform_set_close_handler(void (*handler)(void))
{
    close_handler = handler;
}

void prime_platform_request_close(void)
{
    if (close_handler)
        close_handler();
    else
        prime_platform_quit();
}

void prime_platform_quit(void)
{
    quit_requested = true;
}

bool prime_platform_quit_requested(void)
{
    return quit_requested;
}

void prime_platform_run(void)
{
    while (!quit_requested) {
        uint32_t idle = lv_timer_handler();
        if (quit_requested)
            break;
        if (idle == LV_NO_TIMER_READY || idle > 10)
            idle = 10;
        if (idle)
            prime_platform_wait(idle);
    }
}
