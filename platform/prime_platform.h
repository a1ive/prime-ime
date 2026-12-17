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
#include "prime_keymap.h"
#include "prime_layout.h"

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
/* Like read_file, resolving packaged static resources on UEFI. */
prime_status_t prime_platform_read_asset(const char *path, void **data, size_t *size);
void prime_platform_free_file(void *data);

/*
 * Random access to a file that is too large to read whole (outline fonts,
 * plan.md §9.2). Same paths as read_file. file_read fills exactly len bytes
 * at offset or returns PRIME_E_IO (also past the end of the file).
 */
typedef struct prime_platform_file prime_platform_file_t;
prime_status_t prime_platform_file_open(const char *path, prime_platform_file_t **file,
                                        uint64_t *size);
prime_status_t prime_platform_file_read(prime_platform_file_t *file, uint64_t offset, void *buf,
                                        size_t len);
void prime_platform_file_close(prime_platform_file_t *file);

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
prime_status_t prime_platform_restore_file(const char *path);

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

/* Layout the firmware turns keys into characters with ([keyboard] firmware_layout). */
typedef enum prime_firmware_layout {
    PRIME_FIRMWARE_LAYOUT_AUTO = 0, /* the firmware's HII layout, else US */
    PRIME_FIRMWARE_LAYOUT_US,       /* assume EDK2's US layout */
    PRIME_FIRMWARE_LAYOUT_OFF,      /* no compensation */
} prime_firmware_layout_t;

/*
 * Compensate characters for the user's keyboard layout (prime_layout.h).
 * UEFI only: keyboard must stay valid while set; NULL turns compensation
 * off. The desktop platforms get characters from the system layout and
 * ignore it.
 */
void prime_platform_set_keyboard_layout(const prime_layout_t *keyboard,
                                        prime_firmware_layout_t firmware);

/*
 * The firmware layout in use ("HII", "US (built-in)", "off", "system"), and
 * the table itself (NULL when not compensating).
 */
const char *prime_platform_firmware_layout_name(void);
const prime_layout_t *prime_platform_firmware_layout(void);

/*
 * Load layouts/NAME.ini (path relative to the data root) into km and layout,
 * falling back to the built-in US defaults, log what is wrong with it, and
 * install the layout with prime_platform_set_keyboard_layout(). firmware is
 * the [keyboard] firmware_layout value ("auto", "us", "off"; NULL = auto).
 */
void prime_platform_load_keyboard(const char *path, const char *firmware, prime_keymap_t *km,
                                  prime_layout_t *layout);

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
