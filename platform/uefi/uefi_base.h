/* SPDX-License-Identifier: MPL-2.0 */
/*
 * UEFI services shared by the applications' platform layer and PrimeDxe:
 * monotonic time and files below the image's directory (EFI\PRIME\). No
 * LVGL, no console.
 */
#ifndef PRIME_UEFI_BASE_H
#define PRIME_UEFI_BASE_H

#include "prime_efi.h"
#include "prime_types.h"

/* Call once, after prime_libc_init(). */
void prime_uefi_base_init(EFI_HANDLE image, EFI_SYSTEM_TABLE *st);

uint32_t prime_uefi_ticks_ms(void);

/* "\EFI\PRIME" (no trailing backslash), "" at the volume root. */
const CHAR16 *prime_uefi_data_dir(void);
/* The image's volume could be opened. */
bool prime_uefi_has_files(void);

/*
 * Files: UTF-8 paths, '/' or '\' separated, relative to the data directory,
 * or to the volume root with a leading separator (prime_platform.h).
 */
prime_status_t prime_uefi_read_file(const char *path, void **data, size_t *size);
/* Sequential reads of shipped dictionaries and bitmap fonts only. */
typedef struct prime_asset_stats {
    uint32_t reads, bytes, read_ms, unpack_ms;
} prime_asset_stats_t;

prime_status_t prime_uefi_read_asset(const char *path, void **data, size_t *size,
                                     prime_asset_stats_t *stats);
void prime_uefi_free_file(void *data);
/* Random access (prime_platform_file_open): an open file and its size. */
prime_status_t prime_uefi_open_file(const char *path, EFI_FILE_PROTOCOL **file, uint64_t *size);
/* Exactly len bytes at offset; PRIME_E_IO on errors and short reads. */
prime_status_t prime_uefi_read_at(EFI_FILE_PROTOCOL *file, uint64_t offset, void *buf, size_t len);
/* Write in place, then set the size (the directory is created if needed). */
prime_status_t prime_uefi_write_file(const char *path, const void *data, size_t size);
/*
 * Replace atomically as far as FAT allows: write path.tmp completely, delete
 * path, rename path.tmp to path. After a failure, path is the old file, or
 * missing with path.tmp complete (readers fall back to it; PRIME_TEMP_SUFFIX).
 */
prime_status_t prime_uefi_replace_file(const char *path, const void *data, size_t size);
prime_status_t prime_uefi_restore_file(const char *path);

/*
 * The file path of an image ("\EFI\PRIME\Notepad.efi") from its
 * LoadedImage device path; false if it has none or it does not fit.
 */
bool prime_uefi_image_path(EFI_HANDLE image, CHAR16 *out, size_t chars);

#endif
