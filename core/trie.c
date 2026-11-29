/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Double-array trie queries over a validated prime_dict_t. Every unit access
 * is range-checked: the trie itself is not validated at open time.
 */
#include "prime_dict.h"
#include "prime_utf8.h"

static uint32_t child(const prime_dict_t *d, uint32_t node, uint32_t label)
{
    if (node >= d->unit_count)
        return PRIME_DICT_NODE_NONE;
    int64_t t = (int64_t)d->units[node].base + label;
    if (t <= 0 || t >= (int64_t)d->unit_count || d->units[t].check != node)
        return PRIME_DICT_NODE_NONE;
    return (uint32_t)t;
}

uint32_t prime_dict_step(const prime_dict_t *d, uint32_t node, uint32_t symbol)
{
    uint32_t label = prime_dict_label(d, symbol);
    return label ? child(d, node, label) : PRIME_DICT_NODE_NONE;
}

uint32_t prime_dict_step_label(const prime_dict_t *d, uint32_t node, uint32_t label)
{
    if (label == 0 || label > d->alphabet_count)
        return PRIME_DICT_NODE_NONE;
    return child(d, node, label);
}

uint32_t prime_dict_walk(const prime_dict_t *d, uint32_t node, const char *key, size_t len)
{
    size_t pos = 0;

    while (pos < len && node != PRIME_DICT_NODE_NONE) {
        uint32_t cp;
        pos += prime_utf8_decode(key + pos, len - pos, &cp);
        node = prime_dict_step(d, node, cp);
    }
    return node;
}

static bool terminal_key(const prime_dict_t *d, uint32_t t, uint32_t *key_index)
{
    int32_t k = d->units[t].base;
    if (k < 0 || (uint32_t)k >= d->key_count)
        return false;
    *key_index = (uint32_t)k;
    return true;
}

bool prime_dict_node_key(const prime_dict_t *d, uint32_t node, uint32_t *key_index)
{
    uint32_t t = child(d, node, 0);
    return t != PRIME_DICT_NODE_NONE && terminal_key(d, t, key_index);
}

bool prime_dict_lookup(const prime_dict_t *d, const char *key, size_t len, uint32_t *key_index)
{
    if (len == 0)
        return false;
    uint32_t node = prime_dict_walk(d, PRIME_DICT_ROOT, key, len);
    return node != PRIME_DICT_NODE_NONE && prime_dict_node_key(d, node, key_index);
}

/* LINK fields of unit u (label + 1, 0 = none). u < unit_count. */
static uint32_t link_first(const prime_dict_t *d, uint32_t u)
{
    if (d->link_size == 2)
        return ((const prime_dict_link8_t *)d->links)[u].first;
    return ((const prime_dict_link16_t *)d->links)[u].first;
}

static uint32_t link_next(const prime_dict_t *d, uint32_t u)
{
    if (d->link_size == 2)
        return ((const prime_dict_link8_t *)d->links)[u].next;
    return ((const prime_dict_link16_t *)d->links)[u].next;
}

void prime_dict_iter_init(const prime_dict_t *d, prime_dict_iter_t *it, uint32_t node)
{
    it->node = node;
    it->next = node < d->unit_count ? link_first(d, node) : 0;
}

bool prime_dict_iter_next(const prime_dict_t *d, prime_dict_iter_t *it, uint32_t *label,
                          uint32_t *out)
{
    while (it->next) {
        uint32_t enc = it->next;
        uint32_t t = child(d, it->node, enc - 1);
        if (t == PRIME_DICT_NODE_NONE) {
            it->next = 0; /* corrupt link */
            return false;
        }
        uint32_t next = link_next(d, t);
        it->next = next > enc ? next : 0;
        if (enc == 1)
            continue; /* the terminal */
        *label = enc - 1;
        *out = t;
        return true;
    }
    return false;
}

/*
 * Depth-first walk along the LINK chains: each step goes straight to the
 * next child instead of probing every label of the alphabet. A child that
 * fails the check test or a sibling label that does not increase (both
 * only in a corrupt file) ends the node's chain, so the walk terminates.
 */
bool prime_dict_predict(const prime_dict_t *d, uint32_t node, prime_dict_visit_cb cb, void *user)
{
    struct {
        uint32_t node;
        uint32_t label; /* next child label + 1, 0 = done */
    } stack[PRIME_DICT_MAX_KEY_LEN + 1];
    int depth = 0;

    if (node >= d->unit_count)
        return true;
    stack[0].node = node;
    stack[0].label = link_first(d, node);
    while (depth >= 0) {
        uint32_t s = stack[depth].node;
        uint32_t enc = stack[depth].label;
        if (enc == 0) {
            depth--;
            continue;
        }
        uint32_t l = enc - 1;
        uint32_t t = child(d, s, l);
        if (t == PRIME_DICT_NODE_NONE) {
            stack[depth].label = 0; /* corrupt link */
            continue;
        }
        uint32_t next = link_next(d, t);
        stack[depth].label = next > enc ? next : 0;
        if (l == 0) {
            uint32_t k;
            if (terminal_key(d, t, &k) && !cb(user, k, t, (uint32_t)depth))
                return false;
            continue;
        }
        if (depth + 1 > PRIME_DICT_MAX_KEY_LEN)
            continue; /* corrupt: deeper than any valid key */
        depth++;
        stack[depth].node = t;
        stack[depth].label = link_first(d, t);
    }
    return true;
}

size_t prime_dict_node_path(const prime_dict_t *d, uint32_t node, char *buf, size_t size)
{
    uint32_t labels[PRIME_DICT_MAX_KEY_LEN];
    uint32_t n = 0;
    uint32_t s = node;

    if (size)
        buf[0] = '\0';
    if (s >= d->unit_count)
        return 0;
    for (uint32_t steps = 0; s != PRIME_DICT_ROOT; steps++) {
        uint32_t p = d->units[s].check;
        if (p >= d->unit_count || steps > PRIME_DICT_MAX_KEY_LEN)
            return 0;
        int64_t label = (int64_t)s - d->units[p].base;
        if (label < 0 || label > d->alphabet_count)
            return 0;
        if (label > 0) {
            if (n == PRIME_DICT_MAX_KEY_LEN)
                return 0;
            labels[n++] = (uint32_t)label;
        } else if (steps > 0) {
            return 0; /* a terminal only ever ends a path */
        }
        s = p;
    }

    size_t len = 0;
    while (n) {
        char u[4];
        size_t ul = prime_utf8_encode(prime_dict_symbol(d, labels[--n]), u);
        if (len + ul + 1 > size) {
            if (size)
                buf[0] = '\0';
            return 0;
        }
        for (size_t i = 0; i < ul; i++)
            buf[len++] = u[i];
    }
    if (size)
        buf[len] = '\0';
    return len;
}
