/* SPDX-License-Identifier: MPL-2.0 */
/* Compile a two-key layout once, retaining only dictionary label ranges.
 * A zero second byte indexes completion of an unfinished syllable. */
#include <stdlib.h>
#include <string.h>
#include "double_pinyin.h"

#define DP_MAX_RULES 128
#define DP_MAX_CODES 4

enum { INITIAL, FINAL, SYLLABLE };

typedef struct {
    prime_span_t name, value;
    int kind;
} rule_t;

typedef struct {
    rule_t rules[DP_MAX_RULES];
    uint32_t count;
    bool invalid;
} layout_t;

static bool letter(char ch)
{
    return ch >= 'a' && ch <= 'z';
}

static bool final_key(char ch)
{
    return letter(ch) || ch == ';' || ch == ',' || ch == '.' || ch == '/';
}

static const rule_t *find_rule(const layout_t *l, int kind, const char *s, size_t n)
{
    for (uint32_t i = 0; i < l->count; i++) {
        const rule_t *r = &l->rules[i];
        if (r->kind == kind && r->name.len == n && !memcmp(r->name.ptr, s, n))
            return r;
    }
    return NULL;
}

static bool parse_rule(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                       unsigned line)
{
    layout_t *l = user;
    (void)line;
    int kind = prime_span_eq(section, "initials") ? INITIAL :
               prime_span_eq(section, "finals") ? FINAL :
               prime_span_eq(section, "syllables") ? SYLLABLE : -1;
    if (kind < 0)
        return true;
    l->invalid = true;
    if (l->count == DP_MAX_RULES || key.len > PRIME_DICT_MAX_SPELLING ||
        find_rule(l, kind, key.ptr, key.len) || !value.len)
        return false;
    for (size_t i = 0; i < key.len; i++)
        if (!letter(key.ptr[i]))
            return false;
    /* One key for initials/finals, comma-separated pairs for whole syllables. */
    if (kind == SYLLABLE) {
        if (value.len > DP_MAX_CODES * 3 - 1 || value.len % 3 != 2)
            return false;
        for (size_t i = 0; i < value.len; i += 3)
            if ((i && value.ptr[i - 1] != ',') || !letter(value.ptr[i]) ||
                !final_key(value.ptr[i + 1]))
                return false;
    } else if (value.len != 1 || !(kind == FINAL ? final_key(value.ptr[0]) : letter(value.ptr[0])))
        return false;
    l->rules[l->count++] = (rule_t){ key, value, kind };
    l->invalid = false;
    return true;
}

static uint16_t code(char first, char second)
{
    return (uint16_t)((unsigned char)first * 256u + (unsigned char)second);
}

static void add_pair(dp_map_t *map, uint16_t label, char a, char b)
{
    map->ranges[map->count++] = (dp_range_t){ code(a, b), label, label };
    map->ranges[map->count++] = (dp_range_t){ code(a, 0), label, label };
}

static bool encode(const layout_t *l, const char *s, size_t n, uint16_t label, dp_map_t *map)
{
    const rule_t *whole = find_rule(l, SYLLABLE, s, n);
    if (whole) {
        for (size_t i = 0; i < whole->value.len; i += 3)
            add_pair(map, label, whole->value.ptr[i], whole->value.ptr[i + 1]);
        return true;
    }
    if (n < 2 || !letter(s[0]) || s[0] == 'a' || s[0] == 'e' || s[0] == 'o')
        return false;
    size_t split = n > 2 && s[1] == 'h' && (s[0] == 'z' || s[0] == 'c' || s[0] == 's') ? 2 : 1;
    const rule_t *initial = find_rule(l, INITIAL, s, split);
    const rule_t *final = find_rule(l, FINAL, s + split, n - split);
    if ((!initial && split != 1) || (!final && (n - split != 1 || !letter(s[split]))))
        return false;
    add_pair(map, label, initial ? initial->value.ptr[0] : s[0],
             final ? final->value.ptr[0] : s[split]);
    return true;
}

static int compare_range(const void *a, const void *b)
{
    const dp_range_t *x = a, *y = b;
    return x->key != y->key ? (int)x->key - y->key : (int)x->lo - y->lo;
}

prime_status_t dp_build(prime_method_t *m, prime_span_t ini, const char *const *syl,
                        const uint8_t *lengths, uint32_t max_ranges, dp_map_t **out)
{
    layout_t l = { 0 };
    if (prime_ini_parse(ini.ptr, ini.len, parse_rule, &l, NULL) != PRIME_OK || l.invalid)
        return PRIME_E_FORMAT;
    uint32_t n = m->dict.alphabet_count;
    if (!n || n > 65535)
        return PRIME_E_FORMAT;
    dp_map_t *map = prime_alloc(m->engine, sizeof(*map) + n * 2 * DP_MAX_CODES * sizeof(dp_range_t));
    if (!map)
        return PRIME_E_NOMEM;
    map->count = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (!encode(&l, syl[i], lengths[i], (uint16_t)(i + 1), map)) {
            prime_free(m->engine, map);
            return PRIME_E_FORMAT;
        }
    }
    qsort(map->ranges, map->count, sizeof(dp_range_t), compare_range);
    uint32_t used = 0, runs = 0;
    for (uint32_t i = 0; i < map->count; i++) {
        dp_range_t r = map->ranges[i];
        if (!used || map->ranges[used - 1].key != r.key)
            runs = 0;
        else if (r.lo <= map->ranges[used - 1].hi + 1) {
            map->ranges[used - 1].hi = r.lo;
            continue;
        }
        /* Never silently lose a reading to the graph's per-position cap. */
        if (++runs > max_ranges) {
            prime_free(m->engine, map);
            return PRIME_E_FORMAT;
        }
        map->ranges[used++] = r;
    }
    /* The worst-case workspace is much larger than the persistent index. */
    size_t bytes = sizeof(*map) + used * sizeof(dp_range_t);
    dp_map_t *index = prime_alloc(m->engine, bytes);
    if (!index) {
        prime_free(m->engine, map);
        return PRIME_E_NOMEM;
    }
    map->count = used;
    memcpy(index, map, bytes);
    prime_free(m->engine, map);
    *out = index;
    return PRIME_OK;
}

const dp_range_t *dp_lookup(const dp_map_t *map, char first, char second)
{
    uint16_t key = code(first, second);
    uint32_t a = 0, b = map->count;
    while (a < b) {
        uint32_t mid = a + (b - a) / 2;
        if (map->ranges[mid].key < key)
            a = mid + 1;
        else
            b = mid;
    }
    return a < map->count && map->ranges[a].key == key ? &map->ranges[a] : NULL;
}
