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
 * Read a whole file. Paths are UTF-8, '/' or '\' separated and relative to
 * the data root: the directory containing the application image (EFI\PRIME\
 * on the ESP) or the executable. A path starting with '/' or '\' starts at
 * the root of the data root's volume (UEFI) or is absolute (SDL; so is
 * "C:\..."). The buffer is 16-byte aligned and NUL-terminated (not counted
 * in *size). Free it with prime_platform_free_file().
 */
prime_status_t prime_platform_read_file(const char *path, void **data, size_t *size);
void prime_platform_free_file(void *data);

/*
 * Create or replace a file (same paths as read_file). The directory must
 * exist. Returns PRIME_E_IO on write errors (e.g. read-only media).
 */
prime_status_t prime_platform_write_file(const char *path, const void *data, size_t size);

/*
 * Replace a file so that a failure leaves the old or the new content
 * (prime_host_t.write_file): write path.tmp, then rename it over path. The
 * directory is created if needed.
 */
prime_status_t prime_platform_replace_file(const char *path, const void *data, size_t size);

/* UEFI: the application's image handle and system table (to connect to
 * PrimeDxe, prime_client.h); NULL on other platforms. */
void *prime_platform_efi_image(void);
void *prime_platform_efi_system_table(void);

/*
 * Command-line arguments after the program name and the platform's own
 * options (UEFI Shell: parsed from the image's LoadOptions), UTF-8.
 */
uint32_t prime_platform_arg_count(void);
const char *prime_platform_arg(uint32_t index);

/*
 * Get the next normalized key event without blocking. The action field is
 * not filled in (see prime_keymap_apply()).
 */
bool prime_platform_poll_key(prime_key_event_t *ev);

/* Sleep until input arrives or max_ms elapses. */
void prime_platform_wait(uint32_t max_ms);

/* An application may intercept a window close to confirm unsaved edits. */
void prime_platform_set_close_handler(void (*handler)(void));

/* Ask the main loop (prime_platform_run) to return. */
void prime_platform_quit(void);
bool prime_platform_quit_requested(void);

/* Run the LVGL main loop until prime_platform_quit() is called. */
void prime_platform_run(void);

#ifdef __cplusplus
}
#endif

#endif
