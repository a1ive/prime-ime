/* SPDX-License-Identifier: MPL-2.0 */
/* Platform-independent parts of the platform layer: log ring, main loop. */
#include <stdio.h>
#include <string.h>

#include "prime_platform_lv.h"
#include "prime_platform_internal.h"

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
