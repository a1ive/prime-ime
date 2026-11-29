/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef PRIME_UTF8_H
#define PRIME_UTF8_H

#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PRIME_UTF8_REPLACEMENT 0xfffdu

/*
 * Decode one code point from s[0..len). Returns the number of bytes used
 * (>= 1 when len > 0). Invalid or truncated sequences decode as U+FFFD and
 * consume one byte. Returns 0 only when len == 0.
 */
size_t prime_utf8_decode(const char *s, size_t len, uint32_t *cp);

/* Encode cp into buf (at least 4 bytes). Returns 1..4, or 0 if cp is invalid. */
size_t prime_utf8_encode(uint32_t cp, char *buf);

/* Number of code points in s[0..len). */
size_t prime_utf8_count(const char *s, size_t len);

/* Byte length of the code point before position pos (0 if pos == 0). */
size_t prime_utf8_prev_len(const char *s, size_t pos);

#ifdef __cplusplus
}
#endif

#endif
