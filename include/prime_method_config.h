/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef PRIME_METHOD_CONFIG_H
#define PRIME_METHOD_CONFIG_H

#include "prime_ini.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PRIME_ID_MAX 32
#define PRIME_NAME_MAX 64
#define PRIME_PAGE_SIZE_MAX 9
#define PRIME_DIGIT_SEPARATORS_MAX 8

/* Spans borrow the input buffer. The name falls back to the ID. */
typedef struct {
    prime_span_t id, name, language, indicator, engine;
    prime_span_t dictionary, table, digit_separators;
    uint32_t page_size;
} prime_method_config_t;

bool prime_method_valid_id(const char *id, size_t len);
/* Nonblank UTF-8 text without ASCII control characters. */
bool prime_method_valid_label(prime_span_t label);
/* expected_id is the file stem, or NULL for an in-memory method. */
prime_status_t prime_method_config_parse(const char *ini, size_t len, const char *expected_id,
                                         prime_method_config_t *config, unsigned *err_line);

#ifdef __cplusplus
}
#endif
#endif
