/* SPDX-License-Identifier: MPL-2.0 */
/* Include Clang's declarations before mapping the MS CRT byteswap names.
 * Under -ffreestanding the names alone can produce unresolved CRT calls. */
#include <intrin.h>
#include <string.h>
/* Inline the fixed-size, often unaligned loads in Zstd and xxHash. */
#define memcpy __builtin_memcpy
#define memmove __builtin_memmove
#define memset __builtin_memset
#define _byteswap_ulong __builtin_bswap32
#define _byteswap_uint64 __builtin_bswap64
