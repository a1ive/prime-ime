/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_DOUBLE_PINYIN_H
#define PRIME_DOUBLE_PINYIN_H

#include "prime_internal.h"

/* Equal codes can cover several disjoint ranges of the original SYLL labels. */
typedef struct dp_range {
    uint16_t key, lo, hi;
} dp_range_t;

typedef struct dp_map {
    uint32_t count;
    dp_range_t ranges[];
} dp_map_t;

prime_status_t dp_build(prime_method_t *m, prime_span_t ini, const char *const *syl,
                        const uint8_t *lengths, uint32_t max_ranges, dp_map_t **out);
const dp_range_t *dp_lookup(const dp_map_t *map, char first, char second);

#endif
