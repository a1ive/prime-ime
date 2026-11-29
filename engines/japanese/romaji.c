/* SPDX-License-Identifier: MPL-2.0 */
#include <string.h>
#include "japanese.h"

static bool valid_text(prime_span_t s)
{
    for (size_t i = 0; i < s.len;) {
        uint32_t cp;
        size_t n = prime_utf8_decode(s.ptr + i, s.len - i, &cp);
        if (cp < 0x20 || (cp == PRIME_UTF8_REPLACEMENT && n == 1))
            return false;
        i += n;
    }
    return s.len != 0;
}

static bool parse_rules(const char *s, size_t size, jp_rule_t *out, size_t *count)
{
    *count = 0;
    while (size) {
        const char *end = memchr(s, '\n', size);
        if (!end)
            return false;
        const char *tab = memchr(s, '\t', (size_t)(end - s));
        if (!tab)
            return false;
        const char *carry = memchr(tab + 1, '\t', (size_t)(end - tab - 1));
        jp_rule_t r = {{s, (size_t)(tab - s)},
                       {tab + 1, (size_t)((carry ? carry : end) - tab - 1)},
                       carry ? (size_t)(end - carry - 1) : 0};
        if (!valid_text(r.key) || !valid_text(r.value) || r.key.len > 32 || r.value.len > 32 ||
            r.carry >= r.key.len || (r.carry && memcmp(tab - r.carry, carry + 1, r.carry)))
            return false;
        if (out)
            out[*count] = r;
        ++*count;
        size -= (size_t)(end + 1 - s);
        s = end + 1;
    }
    return *count != 0;
}

prime_status_t jp_method_init(prime_method_t *m)
{
    const prime_dict_t *d = &m->dict;
    size_t nr, nh;
    prime_span_t pos;
    uint32_t unknown;
    if (d->kind != PRIME_DICT_KIND_JAPANESE ||
        !prime_dict_info(d, "unknown_pos", &pos.ptr, &pos.len) || !prime_span_uint(pos, &unknown) ||
        unknown >= d->pos_count || !parse_rules(d->romaji, d->romaji_size, NULL, &nr) ||
        !parse_rules(d->halfwidth, d->halfwidth_size, NULL, &nh) ||
        nr + nh > (SIZE_MAX - sizeof(jp_method_t)) / sizeof(jp_rule_t))
        return PRIME_E_FORMAT;
    jp_method_t *j = prime_alloc(m->engine, sizeof(*j) + (nr + nh) * sizeof(*j->rules));
    if (!j)
        return PRIME_E_NOMEM;
    j->unknown_pos = (uint16_t)unknown;
    parse_rules(d->romaji, d->romaji_size, j->rules, &j->nroma);
    parse_rules(d->halfwidth, d->halfwidth_size, j->rules + nr, &j->nhalf);
    m->data = j;
    return PRIME_OK;
}

static const jp_rule_t *longest(const jp_rule_t *rules, size_t count, const char *s, size_t len,
                                bool *pending)
{
    const jp_rule_t *best = NULL;
    *pending = false;
    for (size_t i = 0; i < count; ++i) {
        size_t n = rules[i].key.len;
        if (memcmp(s, rules[i].key.ptr, n < len ? n : len))
            continue;
        if (n > len)
            *pending = true;
        else if (!best || n > best->key.len)
            best = &rules[i];
    }
    return best;
}

bool jp_compose(prime_context_t *c, jp_frame_t *f, bool finish)
{
    const jp_method_t *m = c->method->data;
    char lower[JP_MAX_RAW];
    for (unsigned i = 0; i < f->raw_len; ++i) {
        char ch = f->raw[i];
        lower[i] = ch >= 'A' && ch <= 'Z' ? (char)(ch + ('a' - 'A')) : ch;
    }
    f->length = 0;
    for (unsigned i = 0; i < f->raw_len;) {
        size_t left = f->raw_len - i;
        bool pending;
        const jp_rule_t *r = longest(m->rules, m->nroma, lower + i, left, &pending);
        prime_span_t value;
        size_t used;
        if (pending && !finish) {
            value = (prime_span_t){f->raw + i, left};
            used = left;
        } else if (r) {
            value = r->value;
            used = r->key.len - r->carry;
            /* A second n can start the next syllable in minna, shinnyuu. */
            if (used == 2 && left > 2 && lower[i] == 'n' && lower[i + 1] == 'n' &&
                strchr("aiueoy", lower[i + 2]))
                used = 1;
        } else {
            uint32_t cp;
            used = prime_utf8_decode(f->raw + i, left, &cp);
            value = (prime_span_t){f->raw + i, used};
        }
        unsigned symbols = (unsigned)prime_utf8_count(value.ptr, value.len);
        for (unsigned k = 1, off = 0; off < value.len; ++k) {
            uint32_t cp;
            off += (unsigned)prime_utf8_decode(value.ptr + off, value.len - off, &cp);
            if (f->length >= JP_MAX_READING)
                return false;
            if (cp >= 0x30a1 && cp <= 0x30f6)
                cp -= 0x60;
            f->reading[f->length] = cp;
            f->raw_end[f->length++] = i + (unsigned)(used * k / symbols);
        }
        i += (unsigned)used;
    }
    return true;
}

static bool put_cp(prime_context_t *c, jp_frame_t *f, uint32_t cp)
{
    char bytes[4];
    size_t n = prime_utf8_encode(cp, bytes);
    return prime_buf_append(c->engine, &f->text, bytes, n);
}

bool jp_script(prime_context_t *c, jp_frame_t *f, unsigned begin, unsigned end, unsigned action,
               jp_word_t *out)
{
    const jp_method_t *m = c->method->data;
    size_t start = f->text.len;
    if (action == PRIME_ACTION_TO_FULL_ALNUM || action == PRIME_ACTION_TO_HALF_ALNUM) {
        unsigned i = begin ? f->raw_end[begin - 1] : 0;
        unsigned stop = end ? f->raw_end[end - 1] : 0;
        while (i < stop) {
            uint32_t cp;
            i += (unsigned)prime_utf8_decode(f->raw + i, stop - i, &cp);
            if (action == PRIME_ACTION_TO_FULL_ALNUM && cp >= 0x21 && cp <= 0x7e)
                cp += 0xfee0;
            else if (action == PRIME_ACTION_TO_HALF_ALNUM && cp >= 0xff01 && cp <= 0xff5e)
                cp -= 0xfee0;
            if (!put_cp(c, f, cp))
                return false;
        }
    } else {
        char katakana[JP_MAX_READING * 4];
        size_t len = 0;
        for (unsigned i = begin; i < end; ++i) {
            uint32_t cp = f->reading[i];
            if (action != PRIME_ACTION_TO_HIRAGANA && cp >= 0x3041 && cp <= 0x3096)
                cp += 0x60;
            len += prime_utf8_encode(cp, katakana + len);
        }
        if (action == PRIME_ACTION_TO_HALF_KATAKANA) {
            for (size_t i = 0; i < len;) {
                bool pending;
                const jp_rule_t *r =
                    longest(m->rules + m->nroma, m->nhalf, katakana + i, len - i, &pending);
                if (r) {
                    if (!prime_buf_append(c->engine, &f->text, r->value.ptr, r->value.len))
                        return false;
                    i += r->key.len;
                } else {
                    uint32_t cp;
                    i += prime_utf8_decode(katakana + i, len - i, &cp);
                    if (!put_cp(c, f, cp))
                        return false;
                }
            }
        } else if (!prime_buf_append(c->engine, &f->text, katakana, len))
            return false;
    }
    *out = (jp_word_t){start, f->text.len - start, m->unknown_pos, m->unknown_pos};
    return true;
}
