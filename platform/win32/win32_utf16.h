/* SPDX-License-Identifier: MPL-2.0 */
/*
 * UTF-8 (IME core) -> UTF-16 (Windows) for PrimeTsf.dll. Invalid UTF-8
 * becomes U+FFFD, as prime_utf8_decode() reads it.
 */
#ifndef PRIME_WIN32_UTF16_H
#define PRIME_WIN32_UTF16_H

#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Convert s[0..len) into out (cap code units, not terminated). Returns the
 * number of code units the whole text needs; only what fits is written,
 * and a surrogate pair is never split.
 */
size_t prime_utf8_to_utf16(const char *s, size_t len, uint16_t *out, size_t cap);

/* UTF-16 length of the first byte_off bytes of s (an offset in a preedit). */
size_t prime_utf16_offset(const char *s, size_t len, size_t byte_off);

#ifdef __cplusplus
}
#endif

#endif
