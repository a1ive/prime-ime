/* SPDX-License-Identifier: MPL-2.0 */
/* Interface between platform/common and the platform back ends. */
#ifndef PRIME_PLATFORM_INTERNAL_H
#define PRIME_PLATFORM_INTERNAL_H

#include <stddef.h>

/* Deliver a pending window close after earlier keys. */
void prime_platform_request_close(void);

/* Write one log line to the platform's debug output (console, stderr). */
void prime_platform_log_sink(const char *line, size_t len);

/* Report an unrecoverable error and terminate. */
__attribute__((noreturn)) void prime_platform_fatal(const char *msg);

/* Register tick and log callbacks with LVGL; call right after lv_init(). */
void prime_platform_lv_setup(void);

#endif
