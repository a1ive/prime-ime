/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_FUZZY_PINYIN_H
#define PRIME_FUZZY_PINYIN_H

#include "prime_internal.h"

typedef struct fuzzy_entry {
    char spelling[PRIME_DICT_MAX_SPELLING];
    uint8_t len;
    uint16_t label, penalty;
} fuzzy_entry_t;

typedef struct fuzzy_map {
    uint32_t count;
    uint8_t max_len;
    fuzzy_entry_t entries[];
} fuzzy_map_t;

prime_status_t fuzzy_build(prime_method_t *m, prime_span_t ini, const char *const *syl,
                           const uint8_t *lengths, uint32_t penalty, fuzzy_map_t **out);
const fuzzy_entry_t *fuzzy_lookup(const fuzzy_map_t *map, const char *s, size_t len);

#endif
