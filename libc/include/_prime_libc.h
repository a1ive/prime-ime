/* SPDX-License-Identifier: MPL-2.0 */
/* Internal helpers shared by the PRIME UEFI libc shim headers. */
#ifndef PRIME_LIBC_INTERNAL_H
#define PRIME_LIBC_INTERNAL_H

#ifdef __cplusplus
#define _PRIME_LIBC_BEGIN extern "C" {
#define _PRIME_LIBC_END }
#else
#define _PRIME_LIBC_BEGIN
#define _PRIME_LIBC_END
#endif

#define _PRIME_NORETURN __attribute__((noreturn))
#define _PRIME_PRINTF(f, a) __attribute__((format(__printf__, f, a)))

#endif
