/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Hangul composition engine (plan.md §3.3). Keys type jamo, which build one
 * precomposed modern syllable (U+AC00..U+D7A3) at a time; the preedit is
 * that syllable, or the lone jamo typed so far as compatibility jamo.
 *
 * The keyboard and the jamo that combine come from the method file, as
 * compatibility jamo (U+3131..U+3163):
 *
 *   [hangul]
 *   r = ㄱ              ; ASCII key = the jamo it types
 *   R = ㄲ              ; a shifted letter without an entry types the plain one
 *   medial.ㅗㅏ = ㅘ     ; <role>.<first><second> = <result>
 *   final.ㄱㅅ = ㄳ
 *   initial.ㄱㅅ = ㄳ    ; an initial pair may also make a lone final
 *
 * Two-set (dubeolsik) rules: a consonant after a vowel becomes the final,
 * if it can be one; a vowel after a final takes the final (or the second
 * half of a final combined from two keys) as the initial of a new syllable,
 * committing the current one. Anything that does not fit commits the
 * syllable and starts the next. Backspace removes the last jamo typed.
 */
#include <string.h>

#include "prime_internal.h"
#include "prime_utf8.h"

#define DONE (PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE)

enum { ROLE_INITIAL, ROLE_MEDIAL, ROLE_FINAL };

#define JAMO_BASE 0x3130u /* jamo values below are code point - JAMO_BASE */
#define CONSONANT_LAST 30 /* ㄱ (1) .. ㅎ (30) */
#define VOWEL_FIRST 31    /* ㅏ (31) .. ㅣ (51) */
#define VOWEL_LAST 51

#define MAX_COMBOS 64
#define MAX_STEPS (sizeof(((prime_hangul_state_t *)0)->steps) / 3)

/* Modern initial (1..19) and final (1..27) index of each compatibility
 * consonant ㄱ..ㅎ, 0 if it cannot be one. */
static const uint8_t initial_index[CONSONANT_LAST] = {
    1, 2, 0, 3, 0, 0, 4, 5, 6, 0, 0, 0, 0, 0, 0,
    0, 7, 8, 9, 0, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
};
static const uint8_t final_index[CONSONANT_LAST] = {
    1, 2, 3, 4, 5, 6, 7, 0, 8, 9, 10, 11, 12, 13, 14,
    15, 16, 17, 0, 18, 19, 20, 21, 22, 0, 23, 24, 25, 26, 27,
};

typedef struct combo {
    uint8_t role, first, second, result;
} combo_t;

typedef struct hangul_method {
    uint8_t keys[95]; /* jamo typed by ASCII 0x21..0x7e, 0 = none */
    combo_t combos[MAX_COMBOS];
    uint32_t ncombos;
} hangul_method_t;

typedef struct syllable {
    uint8_t initial, medial, final;
} syllable_t;

#define H(c) (&(c)->u.hangul)

static bool can_initial(uint32_t j)
{
    return j >= 1 && j <= CONSONANT_LAST && initial_index[j - 1];
}

static bool can_final(uint32_t j)
{
    return j >= 1 && j <= CONSONANT_LAST && final_index[j - 1];
}

static bool is_vowel(uint32_t j)
{
    return j >= VOWEL_FIRST && j <= VOWEL_LAST;
}

/* ------------------------------------------------------------- method */

static prime_status_t hangul_method_init(prime_method_t *m)
{
    hangul_method_t *h = prime_alloc(m->engine, sizeof(*h));
    if (!h)
        return PRIME_E_NOMEM;
    memset(h, 0, sizeof(*h));
    m->data = h;
    return PRIME_OK;
}

static void hangul_method_fini(prime_method_t *m)
{
    prime_free(m->engine, m->data);
    m->data = NULL;
}

/* Exactly count compatibility jamo; returns false otherwise. */
static bool parse_jamo(prime_span_t s, uint8_t *out, size_t count)
{
    size_t pos = 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t cp;
        if (pos >= s.len)
            return false;
        pos += prime_utf8_decode(s.ptr + pos, s.len - pos, &cp);
        if (cp <= JAMO_BASE || cp > JAMO_BASE + VOWEL_LAST)
            return false;
        out[i] = (uint8_t)(cp - JAMO_BASE);
    }
    return pos == s.len;
}

static bool combo_valid(uint32_t role, const uint8_t *j)
{
    switch (role) {
    case ROLE_MEDIAL:
        return is_vowel(j[0]) && is_vowel(j[1]) && is_vowel(j[2]);
    case ROLE_FINAL:
        return can_final(j[0]) && can_final(j[1]) && can_final(j[2]);
    default:
        /* A lone final: the first initial turns into a final too. */
        return can_initial(j[0]) && can_initial(j[1]) &&
               (can_initial(j[2]) || (can_final(j[2]) && can_final(j[0])));
    }
}

static bool hangul_method_option(prime_method_t *m, prime_span_t key, prime_span_t value)
{
    static const char *const roles[] = { "initial.", "medial.", "final." };
    hangul_method_t *h = m->data;
    uint8_t j[3];
    uint32_t k;

    for (uint32_t role = 0; role < 3; ++role) {
        size_t n = strlen(roles[role]);
        if (key.len <= n || memcmp(key.ptr, roles[role], n) != 0)
            continue;
        prime_span_t pair = { key.ptr + n, key.len - n };
        if (!parse_jamo(pair, j, 2) || !parse_jamo(value, j + 2, 1) || !combo_valid(role, j))
            return false;
        uint32_t i = 0;
        while (i < h->ncombos && !(h->combos[i].role == role && h->combos[i].first == j[0] &&
                                   h->combos[i].second == j[1]))
            ++i;
        if (i == MAX_COMBOS)
            return false;
        h->combos[i] = (combo_t){ (uint8_t)role, j[0], j[1], j[2] };
        if (i == h->ncombos)
            h->ncombos++;
        return true;
    }
    if (!prime_ascii_key(key, &k) || !parse_jamo(value, j, 1) ||
        !(can_initial(j[0]) || is_vowel(j[0])))
        return false;
    h->keys[k - 0x21] = j[0];
    return true;
}

static uint32_t combine(const prime_context_t *c, uint32_t role, uint32_t a, uint32_t b)
{
    const hangul_method_t *h = c->method->data;
    for (uint32_t i = 0; i < h->ncombos; ++i)
        if (h->combos[i].role == role && h->combos[i].first == a && h->combos[i].second == b)
            return h->combos[i].result;
    return 0;
}

/* The second half of final r combined from first, 0 if none. */
static uint32_t final_second(const prime_context_t *c, uint32_t first, uint32_t r)
{
    const hangul_method_t *h = c->method->data;
    for (uint32_t i = 0; i < h->ncombos; ++i)
        if (h->combos[i].role == ROLE_FINAL && h->combos[i].first == first &&
            h->combos[i].result == r)
            return h->combos[i].second;
    return 0;
}

/* The jamo a key types, 0 if none. Caps Lock does not change the jamo:
 * only Shift does. */
static uint32_t key_jamo(const prime_context_t *c, const prime_key_event_t *ev, uint32_t ch)
{
    const hangul_method_t *h = c->method->data;
    if ((ev->mods & PRIME_MOD_CAPS_LOCK) && ((ch | 0x20) >= 'a' && (ch | 0x20) <= 'z'))
        ch ^= 0x20;
    if (ch < 0x21 || ch > 0x7e)
        return 0;
    if (!h->keys[ch - 0x21] && ch >= 'A' && ch <= 'Z')
        ch += 0x20;
    return h->keys[ch - 0x21];
}

/* ------------------------------------------------------------ syllable */

static syllable_t current(const prime_context_t *c)
{
    const uint8_t *s = H(c)->steps[H(c)->depth - 1];
    return (syllable_t){ s[0], s[1], s[2] };
}

static size_t render(syllable_t s, char *out)
{
    size_t n = 0;
    if (s.initial && s.medial) {
        uint32_t cp = 0xac00u + ((initial_index[s.initial - 1] - 1u) * 21u +
                                 (s.medial - VOWEL_FIRST)) * 28u;
        if (s.final)
            cp += final_index[s.final - 1];
        return prime_utf8_encode(cp, out);
    }
    if (s.initial)
        n += prime_utf8_encode(JAMO_BASE + s.initial, out + n);
    if (s.medial)
        n += prime_utf8_encode(JAMO_BASE + s.medial, out + n);
    if (s.final)
        n += prime_utf8_encode(JAMO_BASE + s.final, out + n);
    return n;
}

static void show(prime_context_t *c)
{
    char buf[12];
    size_t n = H(c)->depth ? render(current(c), buf) : 0;
    prime_ctx_set_preedit(c, buf, n);
}

static void push(prime_context_t *c, uint32_t initial, uint32_t medial, uint32_t final)
{
    if (H(c)->depth == MAX_STEPS) {
        memmove(H(c)->steps[0], H(c)->steps[1], (MAX_STEPS - 1) * sizeof(H(c)->steps[0]));
        H(c)->depth--;
    }
    uint8_t *s = H(c)->steps[H(c)->depth++];
    s[0] = (uint8_t)initial;
    s[1] = (uint8_t)medial;
    s[2] = (uint8_t)final;
}

/* Commit syllable s (the current one, possibly changed) and forget its steps. */
static void commit_syllable(prime_context_t *c, syllable_t s)
{
    char buf[12];
    size_t n = render(s, buf);
    if (n)
        prime_ctx_commit_append(c, buf, n);
    H(c)->depth = 0;
}

static void commit_current(prime_context_t *c)
{
    if (H(c)->depth)
        commit_syllable(c, current(c));
}

/* Commit s and start a new syllable from initial + medial. */
static void next_syllable(prime_context_t *c, syllable_t s, uint32_t initial, uint32_t medial)
{
    commit_syllable(c, s);
    if (initial)
        push(c, initial, 0, 0);
    push(c, initial, medial, 0);
}

static void type_consonant(prime_context_t *c, uint32_t j)
{
    syllable_t s = H(c)->depth ? current(c) : (syllable_t){ 0, 0, 0 };
    uint32_t r;

    if (s.final) {
        r = can_final(j) ? combine(c, ROLE_FINAL, s.final, j) : 0;
        if (r) {
            push(c, s.initial, s.medial, r);
            return;
        }
    } else if (s.medial) {
        if (s.initial && can_final(j)) {
            push(c, s.initial, s.medial, j);
            return;
        }
    } else if (s.initial) {
        r = combine(c, ROLE_INITIAL, s.initial, j);
        if (can_initial(r)) {
            push(c, r, 0, 0);
            return;
        }
        if (can_final(r) && can_final(s.initial)) {
            /* A lone final: so that a vowel can split it again, the first
             * step becomes the first consonant as a final. */
            uint8_t *first = H(c)->steps[H(c)->depth - 1];
            first[0] = 0;
            first[2] = (uint8_t)s.initial;
            push(c, 0, 0, r);
            return;
        }
    } else {
        push(c, j, 0, 0);
        return;
    }
    commit_current(c);
    push(c, j, 0, 0);
}

static void type_vowel(prime_context_t *c, uint32_t j)
{
    syllable_t s = H(c)->depth ? current(c) : (syllable_t){ 0, 0, 0 };

    if (s.final) {
        /* A final typed as two consonants gives up its second half. */
        const uint8_t *prev = H(c)->depth > 1 ? H(c)->steps[H(c)->depth - 2] : NULL;
        if (prev && prev[2] && prev[2] != s.final) {
            uint32_t second = final_second(c, prev[2], s.final);
            if (can_initial(second)) {
                next_syllable(c, (syllable_t){ s.initial, s.medial, prev[2] }, second, j);
                return;
            }
        } else if (can_initial(s.final)) {
            next_syllable(c, (syllable_t){ s.initial, s.medial, 0 }, s.final, j);
            return;
        }
    } else if (s.medial) {
        uint32_t r = combine(c, ROLE_MEDIAL, s.medial, j);
        if (r) {
            push(c, s.initial, r, 0);
            return;
        }
    } else {
        push(c, s.initial, j, 0);
        return;
    }
    commit_current(c);
    push(c, 0, j, 0);
}

/* ---------------------------------------------------------------- keys */

static uint32_t process(prime_context_t *c, const prime_key_event_t *ev, uint32_t ch)
{
    uint32_t j = key_jamo(c, ev, ch);

    if (j) {
        if (is_vowel(j))
            type_vowel(c, j);
        else
            type_consonant(c, j);
        show(c);
        return DONE;
    }
    if (!H(c)->depth)
        return 0;
    switch (ev->action) {
    case PRIME_ACTION_BACKSPACE:
        H(c)->depth--;
        show(c);
        return DONE;
    case PRIME_ACTION_CANCEL:
        commit_current(c);
        show(c);
        return DONE;
    default:
        break;
    }
    /* Any other key ends the syllable. Characters are typed after it;
     * other keys (Enter, arrows...) go on to the application. */
    commit_current(c);
    show(c);
    if (!ch)
        return PRIME_RESULT_UPDATE;
    char u[4];
    prime_ctx_commit_append(c, u, prime_utf8_encode(ch, u));
    return DONE;
}

/* ------------------------------------------------- failed calls (§6) */

/*
 * A call that runs out of memory leaves the context as it was: restore the
 * steps and the preedit, which was this long before, so it fits. The
 * context drops the commit text the call added.
 */
static uint32_t checked(prime_context_t *c, const prime_hangul_state_t *saved, uint32_t r)
{
    if (!c->oom)
        return r;
    c->u.hangul = *saved;
    show(c);
    c->oom = false;
    return PRIME_RESULT_NOMEM;
}

static void hangul_reset(prime_context_t *c)
{
    H(c)->depth = 0;
}

static uint32_t hangul_process_key(prime_context_t *c, const prime_key_event_t *ev,
                                   uint32_t ch)
{
    if (!c->preedit.len)
        H(c)->depth = 0; /* the union may hold another engine's state */
    prime_hangul_state_t saved = c->u.hangul;
    return checked(c, &saved, process(c, ev, ch));
}

static uint32_t hangul_select(prime_context_t *c, uint32_t index)
{
    (void)c;
    (void)index;
    return 0; /* no candidates */
}

static uint32_t hangul_commit(prime_context_t *c)
{
    if (!c->preedit.len)
        return 0;
    prime_hangul_state_t saved = c->u.hangul;
    commit_current(c);
    show(c);
    return checked(c, &saved, DONE);
}

const prime_engine_class_t prime_hangul_engine_class = {
    .name = "hangul",
    .needs_dict = false,
    .method_init = hangul_method_init,
    .method_option = hangul_method_option,
    .method_fini = hangul_method_fini,
    .reset = hangul_reset,
    .process_key = hangul_process_key,
    .select = hangul_select,
    .commit = hangul_commit,
    .resize_segment = NULL,
};
