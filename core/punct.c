/* SPDX-License-Identifier: MPL-2.0 */
/* Punctuation mapping ([punct] section of a method file) and key text. */
#include <string.h>

#include "prime_internal.h"
#include "prime_utf8.h"

uint32_t prime_key_event_char(const prime_key_event_t *ev)
{
    unsigned m = ev->mods;
    bool alt_blocks = (m & PRIME_MOD_ALT) && !(m & PRIME_MOD_ALTGR);

    if (ev->text < 0x20 || ev->text == 0x7f || (m & (PRIME_MOD_CTRL | PRIME_MOD_SUPER)) ||
        alt_blocks)
        return 0;
    return ev->text;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* An INI key naming one printable ASCII key: the character itself or U+XX
 * (for ; # [ = which cannot start an INI line). */
bool prime_ascii_key(prime_span_t key, uint32_t *out)
{
    uint32_t k;

    if (key.len == 1) {
        k = (uint8_t)key.ptr[0];
    } else if (key.len >= 3 && (key.ptr[0] == 'U' || key.ptr[0] == 'u') && key.ptr[1] == '+' &&
               key.len <= 6) {
        k = 0;
        for (size_t i = 2; i < key.len; i++) {
            int h = hexval(key.ptr[i]);
            if (h < 0)
                return false;
            k = k * 16 + (uint32_t)h;
        }
    } else {
        return false;
    }
    *out = k;
    return k > 0x20 && k < 0x7f;
}

bool prime_display_parse(prime_display_t *d, prime_span_t key, prime_span_t value)
{
    uint32_t k;
    if (!prime_ascii_key(key, &k) || value.len == 0 || value.len > PRIME_DISPLAY_MAX)
        return false;
    for (size_t i = 0; i < value.len;) {
        uint32_t cp;
        size_t n = prime_utf8_decode(value.ptr + i, value.len - i, &cp);
        if (cp < 0x20 || (cp == PRIME_UTF8_REPLACEMENT && n == 1))
            return false;
        i += n;
    }
    memcpy(d->text[k - 0x21], value.ptr, value.len);
    d->len[k - 0x21] = (uint8_t)value.len;
    return true;
}

size_t prime_display_map(const prime_display_t *d, const char *s, size_t n, char *out,
                         size_t size)
{
    size_t len = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)s[i];
        const char *t = (const char *)&s[i];
        size_t tn = 1;
        if (ch > 0x20 && ch < 0x7f && d->len[ch - 0x21]) {
            t = d->text[ch - 0x21];
            tn = d->len[ch - 0x21];
        }
        if (tn > size - len)
            break;
        memcpy(out + len, t, tn);
        len += tn;
    }
    return len;
}

bool prime_punct_parse(prime_punct_t *p, prime_span_t key, prime_span_t value)
{
    uint32_t k;

    if (!prime_ascii_key(key, &k))
        return false;

    /* Value: one or two outputs separated by spaces. */
    prime_punct_item_t item;
    memset(&item, 0, sizeof(item));
    item.key = (uint8_t)k;
    size_t pos = 0;
    while (pos < value.len) {
        while (pos < value.len && value.ptr[pos] == ' ')
            pos++;
        size_t start = pos;
        while (pos < value.len && value.ptr[pos] != ' ')
            pos++;
        size_t n = pos - start;
        if (!n)
            break;
        if (item.count == 2 || n > PRIME_PUNCT_OUT_MAX)
            return false;
        memcpy(item.out[item.count], value.ptr + start, n);
        item.len[item.count] = (uint8_t)n;
        item.count++;
    }

    /* Replace an earlier entry for the same key. */
    for (uint32_t i = 0; i < p->count; i++) {
        if (p->items[i].key == k) {
            if (item.count == 0) {
                p->items[i] = p->items[--p->count];
            } else {
                p->items[i] = item;
            }
            return true;
        }
    }
    if (item.count == 0)
        return true; /* "x =" unmaps x */
    if (p->count == sizeof(p->items) / sizeof(p->items[0]))
        return false;
    p->items[p->count++] = item;
    return true;
}

bool prime_ctx_punct(prime_context_t *c, uint32_t ch, const char **out, size_t *len)
{
    const prime_punct_t *p;

    if (!c->method || ch <= 0x20 || ch >= 0x7f)
        return false;
    p = &c->method->punct;
    if (c->ascii_punct) {
        /* Normally pass the key through. Zhuyin needs shifted keys for , and . */
        if (!p->ascii[ch - 0x21])
            return false;
        *out = &p->ascii[ch - 0x21];
        *len = 1;
        return true;
    }
    if (c->last_char >= '0' && c->last_char <= '9' && strchr(p->digit_separators, (int)ch))
        return false;
    for (uint32_t i = 0; i < p->count; i++) {
        const prime_punct_item_t *it = &p->items[i];
        if (it->key != ch)
            continue;
        uint32_t which = 0;
        if (it->count == 2) {
            uint32_t bit = 1u << (ch & 31);
            uint32_t *word = &c->punct_alt[ch >> 5];
            which = (*word & bit) ? 1 : 0;
            *word ^= bit;
        }
        *out = it->out[which];
        *len = it->len[which];
        return true;
    }
    return false;
}
