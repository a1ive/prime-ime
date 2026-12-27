/* SPDX-License-Identifier: MPL-2.0 */
/* Compile bidirectional rules into typed spelling -> canonical SYLL label.
 * Only dictionary syllables seed the expansion, never aliases or other rules. */
#include <stdlib.h>
#include <string.h>
#include "fuzzy_pinyin.h"

#define MAX_RULES 128
#define MAX_ENTRIES 16384

enum { INITIAL, FINAL, SYLLABLE };

typedef struct {
    prime_span_t a, b;
    int kind;
} rule_t;

typedef struct {
    rule_t rules[MAX_RULES];
    uint32_t count;
    bool invalid;
} rules_t;

static bool equal(prime_span_t a, prime_span_t b)
{
    return a.len == b.len && !memcmp(a.ptr, b.ptr, a.len);
}

static bool valid(prime_span_t word)
{
    if (!word.len || word.len > PRIME_DICT_MAX_SPELLING)
        return false;
    for (size_t i = 0; i < word.len; i++)
        if (word.ptr[i] < 'a' || word.ptr[i] > 'z')
            return false;
    return true;
}

static bool parse_rule(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                       unsigned line)
{
    rules_t *r = user;
    (void)line;
    int kind = prime_span_eq(section, "fuzzy_initial") ? INITIAL :
               prime_span_eq(section, "fuzzy_final") ? FINAL :
               prime_span_eq(section, "fuzzy_syllable") ? SYLLABLE : -1;
    if (kind < 0)
        return true;
    r->invalid = true;
    if (!valid(key) || !value.len)
        return false;
    size_t pos = 0;
    while (pos < value.len) {
        size_t start = pos;
        while (pos < value.len && value.ptr[pos] != ' ' && value.ptr[pos] != '\t')
            pos++;
        prime_span_t other = { value.ptr + start, pos - start };
        if (!valid(other) || r->count == MAX_RULES)
            return false;
        if (!equal(key, other))
            r->rules[r->count++] = (rule_t){ key, other, kind };
        while (pos < value.len && (value.ptr[pos] == ' ' || value.ptr[pos] == '\t'))
            pos++;
    }
    r->invalid = false;
    return true;
}

/* Split the written form, including y/w. A vowel can start a whole final. */
static size_t initial_len(const char *s, size_t n)
{
    if (s[0] == 'a' || s[0] == 'e' || s[0] == 'o')
        return 0;
    if (n > 1 && s[1] == 'h' && (s[0] == 'z' || s[0] == 'c' || s[0] == 's'))
        return 2;
    return 1;
}

static bool emit(fuzzy_map_t *map, uint32_t *count, uint16_t label, prime_span_t a,
                 prime_span_t b, uint32_t penalty)
{
    size_t len = a.len + b.len;
    if (len > PRIME_DICT_MAX_SPELLING || *count == MAX_ENTRIES)
        return false;
    if (map) {
        fuzzy_entry_t *entry = &map->entries[*count];
        memcpy(entry->spelling, a.ptr, a.len);
        if (b.len)
            memcpy(entry->spelling + a.len, b.ptr, b.len);
        entry->len = (uint8_t)len;
        entry->label = label;
        entry->penalty = (uint16_t)(penalty > 65535 ? 65535 : penalty);
        if (len > map->max_len)
            map->max_len = (uint8_t)len;
    }
    (*count)++;
    return true;
}

static bool expand(const rules_t *rules, fuzzy_map_t *map, uint32_t *count, uint16_t label,
                   const char *s, size_t n, uint32_t penalty)
{
    size_t split = initial_len(s, n);
    prime_span_t parts[] = { { s, split }, { s + split, n - split }, { s, n } };
    prime_span_t initials[MAX_RULES + 1], finals[MAX_RULES + 1];
    uint32_t ni = 1, nf = 1;
    initials[0] = parts[INITIAL];
    finals[0] = parts[FINAL];
    for (uint32_t i = 0; i < rules->count; i++) {
        const rule_t *r = &rules->rules[i];
        prime_span_t part = parts[r->kind], alt;
        if (equal(part, r->a))
            alt = r->b;
        else if (equal(part, r->b))
            alt = r->a;
        else
            continue;
        if (r->kind == SYLLABLE) {
            if (!emit(map, count, label, alt, (prime_span_t){ 0 }, penalty))
                return false;
        } else if (r->kind == INITIAL && split < n)
            initials[ni++] = alt;
        else if (r->kind == FINAL)
            finals[nf++] = alt;
    }
    for (uint32_t i = 0; i < ni; i++)
        for (uint32_t j = 0; j < nf; j++)
            if ((i || j) && !emit(map, count, label, initials[i], finals[j],
                                  i && j ? 2 * penalty : penalty))
                return false;
    return true;
}

static int compare(const void *pa, const void *pb)
{
    const fuzzy_entry_t *a = pa, *b = pb;
    int d = (int)a->len - b->len;
    if (!d)
        d = memcmp(a->spelling, b->spelling, a->len);
    if (!d)
        d = (int)a->label - b->label;
    return d ? d : (int)a->penalty - b->penalty;
}

prime_status_t fuzzy_build(prime_method_t *m, prime_span_t ini, const char *const *syl,
                           const uint8_t *lengths, uint32_t penalty, fuzzy_map_t **out)
{
    *out = NULL;
    rules_t rules = { 0 };
    if (prime_ini_parse(ini.ptr, ini.len, parse_rule, &rules, NULL) != PRIME_OK || rules.invalid)
        return PRIME_E_FORMAT;
    if (!rules.count)
        return PRIME_OK;
    /* Count first so the retained index needs a single allocation. */
    fuzzy_map_t *map = NULL;
    for (unsigned pass = 0; pass < 2; pass++) {
        uint32_t count = 0;
        for (uint32_t i = 0; i < m->dict.alphabet_count; i++)
            if (!expand(&rules, map, &count, (uint16_t)(i + 1), syl[i], lengths[i], penalty)) {
                prime_free(m->engine, map);
                return PRIME_E_FORMAT;
            }
        if (!count)
            return PRIME_OK;
        if (!pass) {
            map = prime_alloc(m->engine, sizeof(*map) + count * sizeof(fuzzy_entry_t));
            if (!map)
                return PRIME_E_NOMEM;
            map->count = count;
            map->max_len = 0;
        }
    }
    qsort(map->entries, map->count, sizeof(fuzzy_entry_t), compare);
    /* Multiple rules can produce the same spelling and label. Keep the cheapest. */
    uint32_t kept = 0;
    for (uint32_t i = 0; i < map->count; i++) {
        fuzzy_entry_t *e = &map->entries[i];
        if (kept && e->label == map->entries[kept - 1].label &&
            e->len == map->entries[kept - 1].len &&
            !memcmp(e->spelling, map->entries[kept - 1].spelling, e->len))
            continue;
        map->entries[kept++] = *e;
    }
    map->count = kept;
    *out = map;
    return PRIME_OK;
}

const fuzzy_entry_t *fuzzy_lookup(const fuzzy_map_t *map, const char *s, size_t len)
{
    uint32_t lo = 0, hi = map->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const fuzzy_entry_t *e = &map->entries[mid];
        if (e->len < len || (e->len == len && memcmp(e->spelling, s, len) < 0))
            lo = mid + 1;
        else
            hi = mid;
    }
    return map->entries + lo;
}
