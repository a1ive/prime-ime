/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_MIXED_H
#define PRIME_MIXED_H

#include "prime_internal.h"

/* Worst spelling on a word or sentence path, independent of its cost. */
enum { MIX_FULL, MIX_CORRECTED, MIX_COMPLETED, MIX_ABBREV, MIX_RAW, MIX_LEARNED };
enum { MIX_SMART, MIX_WUBI_FIRST, MIX_PINYIN_FIRST };

typedef struct {
    uint32_t priority, max_length, limit;
    bool completion, show_source;
} mixed_opts_t;

/* Only mixed contexts allocate this scratch space. The final list always
 * uses input offsets in node, even for table candidates. */
typedef struct {
    uint8_t quality[PRIME_MAX_CANDIDATES];
    bool completion[PRIME_MAX_CANDIDATES];
    prime_cand_t phonetic[PRIME_MAX_CANDIDATES];
    prime_cand_t table[PRIME_MAX_CANDIDATES];
} mixed_state_t;

bool prime_mixed_option(mixed_opts_t *o, prime_span_t key, prime_span_t value);
bool prime_mixed_table_hit(const prime_dict_t *d, const char *input, uint32_t len,
                           const char *text, uint32_t text_len);
bool prime_mixed_merge(prime_context_t *c, mixed_state_t *s, const mixed_opts_t *o,
                       const char *input, uint32_t len, uint32_t *seen);

#endif
