/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Minimal, allocation-free INI parser.
 *
 *   ; comment            # comment
 *   [section]
 *   key = value          (whitespace around key and value is trimmed)
 *
 * A UTF-8 BOM is skipped. Values may be quoted with "..." to keep
 * surrounding whitespace. Strings are passed as (pointer, length) spans
 * into the original buffer and are not NUL-terminated.
 */
#ifndef PRIME_INI_H
#define PRIME_INI_H

#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct prime_span {
    const char *ptr;
    size_t len;
} prime_span_t;

/* Return false to stop parsing. */
typedef bool (*prime_ini_cb)(void *user, prime_span_t section, prime_span_t key,
                             prime_span_t value, unsigned line);

/*
 * Parse text[0..len). Lines that are neither sections, comments nor
 * key/value pairs are reported through err_line (first one only).
 * Returns PRIME_OK, or PRIME_E_FORMAT if a malformed line was seen.
 */
prime_status_t prime_ini_parse(const char *text, size_t len, prime_ini_cb cb, void *user,
                               unsigned *err_line);

/* Case-insensitive comparison of a span with a NUL-terminated ASCII string. */
bool prime_span_eq(prime_span_t s, const char *str);

/* Copy a span into a fixed buffer (truncated, NUL-terminated). */
void prime_span_copy(prime_span_t s, char *dst, size_t size);
/* "true"/"yes"/"on"/"1" and "false"/"no"/"off"/"0". */
bool prime_span_bool(prime_span_t s, bool *out);
/* Decimal unsigned integer. */
bool prime_span_uint(prime_span_t s, uint32_t *out);

#ifdef __cplusplus
}
#endif

#endif
