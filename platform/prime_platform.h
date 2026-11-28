/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Platform abstraction used by PRIME applications (Notepad, Keyboard
 * Inspector). Implemented by platform/uefi and platform/sdl.
 *
 * The IME core never calls into this layer.
 *
 * Program flow: the platform's entry point (efi_main / main) initializes the
 * platform and LVGL, then calls prime_app_main(), which the application
 * provides.
 */
#ifndef PRIME_PLATFORM_H
#define PRIME_PLATFORM_H

#include <stdarg.h>
#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Implemented by the application. Returns 0 on success. */
int prime_app_main(void);

/* "uefi" or "sdl"; also selects the [keymap.<name>] section. */
const char *prime_platform_name(void);

/* Human-readable description of the keyboard backend in use. */
const char *prime_platform_keyboard_backend(void);

/* Debug log. UEFI: ConOut until graphics start, plus an in-memory ring. */
void prime_platform_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void prime_platform_vlog(const char *fmt, va_list ap);

/* Copy the most recent log text (UTF-8, '\n' separated) into buf. */
size_t prime_platform_log_tail(char *buf, size_t size);

/* Monotonic milliseconds since start-up. */
uint32_t prime_platform_ticks_ms(void);

/*
 * Read a whole file relative to the data root ('/' separated). The data root
 * is the directory containing the application image (EFI\PRIME\ on the ESP)
 * or the executable. The buffer is 16-byte aligned and NUL-terminated
 * (not counted in *size). Free it with prime_platform_free_file().
 */
prime_status_t prime_platform_read_file(const char *path, void **data, size_t *size);
void prime_platform_free_file(void *data);

/*
 * Get the next normalized key event without blocking. The action field is
 * not filled in (see prime_keymap_apply()).
 */
bool prime_platform_poll_key(prime_key_event_t *ev);

/* Sleep until input arrives or max_ms elapses. */
void prime_platform_wait(uint32_t max_ms);

/* Ask the main loop (prime_platform_run) to return. */
void prime_platform_quit(void);
bool prime_platform_quit_requested(void);

/* Run the LVGL main loop until prime_platform_quit() is called. */
void prime_platform_run(void);

#ifdef __cplusplus
}
#endif

#endif
