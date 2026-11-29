/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PRIME UEFI libc shim: initialization and firmware glue.
 *
 * The shim covers what LVGL (configured with LV_STDLIB_BUILTIN), MD4C and,
 * later, FreeType need. Heap memory comes from BootServices->AllocatePool
 * with the image's data type (EfiLoaderData for applications,
 * EfiBootServicesData for PrimeDxe); console output goes to
 * SystemTable->ConOut.
 */
#ifndef PRIME_LIBC_H
#define PRIME_LIBC_H

#include <stddef.h>
#include "_prime_libc.h"

_PRIME_LIBC_BEGIN

/* Must be called first from the image entry point. */
void prime_libc_init(void *image_handle, void *system_table);

/* Called by abort()/exit() before the image exits; may be NULL. */
void prime_libc_set_exit_hook(void (*hook)(int status));

/* Write UTF-8 text to ConOut ('\n' becomes "\r\n"). */
void prime_libc_console_write(const char *s, size_t len);

/* Allocate/free whole pages (4 KiB). Used for large pools. */
void *prime_libc_alloc_pages(size_t size);
void prime_libc_free_pages(void *ptr, size_t size);

_PRIME_LIBC_END

#endif
