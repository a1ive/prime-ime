/* SPDX-License-Identifier: MPL-2.0 */
/* *.dict builder: see dictbuild.h and include/prime_dict_format.h. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dictbuild.h"
#include "prime_dict.h"
#include "prime_utf8.h"

typedef struct record {
    uint32_t key;      /* offset into keybuf (UTF-8) */
    uint32_t key_len;
    uint32_t text;     /* offset into textbuf */
    uint32_t text_len;
    uint32_t cost;
    prime_dict_pos_t pos;
    uint32_t seq;      /* input order, for a stable sort */
    uint32_t lab;      /* offset into labels */
    uint32_t lab_len;
} record_t;

typedef struct {
    char *p;
    size_t len, cap;
} buf_t;

struct prime_dictbuild {
    uint32_t kind;
    buf_t info;
    const void *grammar[5];
    size_t grammar_size[5];
    buf_t aliases; /* phonetic: "alias\0syllable\0" pairs */
    buf_t syll;    /* phonetic: SYLL section */
    bool phonetic_done; /* keys rewritten to symbols */
    uint32_t nsyllables;
    buf_t keybuf;
    buf_t textbuf;
    record_t *rec;
    size_t nrec, caprec;
    char err[256];
    prime_dictbuild_stats_t stats;

    /* finish() state */
    uint16_t *labels;
    uint32_t *alphabet;
    uint32_t nalpha;
    /* double array */
    int32_t *base;
    uint32_t *check;
    uint16_t *lfirst, *lnext; /* LINK pairs: label + 1, 0 = none */
    int32_t *fnext, *fprev; /* free list (circular, -1 when empty) */
    int32_t fhead;
    uint32_t cap;
    uint32_t used_max;
    /* unique keys: index of their first record */
    uint32_t *keyrec;
    uint32_t nkeys;
};

void prime_dictbuild_grammar(prime_dictbuild_t *b, unsigned index, const void *data, size_t size)
{
    if (index < 5) {
        b->grammar[index] = data;
        b->grammar_size[index] = size;
    }
}

static int fail(prime_dictbuild_t *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b->err, sizeof(b->err), fmt, ap);
    va_end(ap);
    return -1;
}

static int buf_add(buf_t *bf, const void *p, size_t n)
{
    if (bf->len + n > bf->cap) {
        size_t cap = bf->cap ? bf->cap : 4096;
        while (cap < bf->len + n)
            cap *= 2;
        char *np = realloc(bf->p, cap);
        if (!np)
            return -1;
        bf->p = np;
        bf->cap = cap;
    }
    memcpy(bf->p + bf->len, p, n);
    bf->len += n;
    return 0;
}

static int buf_pad(buf_t *bf, size_t align)
{
    static const char zero[16];
    while (bf->len % align) {
        if (buf_add(bf, zero, 1))
            return -1;
    }
    return 0;
}

prime_dictbuild_t *prime_dictbuild_new(uint32_t kind)
{
    prime_dictbuild_t *b = calloc(1, sizeof(*b));
    if (b)
        b->kind = kind;
    return b;
}

static void free_build_state(prime_dictbuild_t *b)
{
    free(b->labels);
    free(b->alphabet);
    free(b->base);
    free(b->check);
    free(b->lfirst);
    free(b->lnext);
    b->lfirst = b->lnext = NULL;
    free(b->fnext);
    free(b->fprev);
    free(b->keyrec);
    b->labels = NULL;
    b->alphabet = NULL;
    b->base = NULL;
    b->check = NULL;
    b->fnext = b->fprev = NULL;
    b->keyrec = NULL;
    b->cap = 0;
}

void prime_dictbuild_free(prime_dictbuild_t *b)
{
    if (!b)
        return;
    free_build_state(b);
    free(b->info.p);
    free(b->aliases.p);
    free(b->syll.p);
    free(b->keybuf.p);
    free(b->textbuf.p);
    free(b->rec);
    free(b);
}

const char *prime_dictbuild_error(const prime_dictbuild_t *b)
{
    return b->err;
}

void prime_dictbuild_get_stats(const prime_dictbuild_t *b, prime_dictbuild_stats_t *st)
{
    *st = b->stats;
}

int prime_dictbuild_info(prime_dictbuild_t *b, const char *key, const char *value)
{
    if (!*key || strchr(key, '=') || strchr(key, '\n') || strchr(value, '\n'))
        return fail(b, "bad INFO line '%s'", key);
    if (buf_add(&b->info, key, strlen(key)) || buf_add(&b->info, "=", 1) ||
        buf_add(&b->info, value, strlen(value)) || buf_add(&b->info, "\n", 1))
        return fail(b, "out of memory");
    return 0;
}

static bool valid_utf8(const char *s, size_t len, size_t *count)
{
    size_t pos = 0, n = 0;
    while (pos < len) {
        uint32_t cp;
        size_t l = prime_utf8_decode(s + pos, len - pos, &cp);
        if (cp == PRIME_UTF8_REPLACEMENT &&
            !(l == 3 && memcmp(s + pos, "\xef\xbf\xbd", 3) == 0))
            return false;
        if (cp == 0)
            return false;
        pos += l;
        n++;
    }
    *count = n;
    return true;
}

static bool spelling_char(char c)
{
    return c > ' ' && c < 0x7f && c != '\'';
}

/* A valid spelling: 1..PRIME_DICT_MAX_SPELLING spelling characters. */
static bool valid_spelling(const char *s, size_t n)
{
    if (n == 0 || n > PRIME_DICT_MAX_SPELLING)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (!spelling_char(s[i]))
            return false;
    }
    return true;
}

/* Phonetic key: syllables separated by single spaces. Returns the count. */
static size_t count_syllables(const char *key, size_t len)
{
    size_t n = 0, pos = 0;
    while (pos <= len) {
        size_t start = pos;
        while (pos < len && key[pos] != ' ')
            pos++;
        if (!valid_spelling(key + start, pos - start))
            return 0;
        n++;
        pos++; /* the space, or past the end */
    }
    return n;
}

int prime_dictbuild_alias(prime_dictbuild_t *b, const char *alias, const char *syllable)
{
    if (!valid_spelling(alias, strlen(alias)) || !valid_spelling(syllable, strlen(syllable)))
        return fail(b, "bad syllable alias '%s' -> '%s'", alias, syllable);
    if (buf_add(&b->aliases, alias, strlen(alias) + 1) ||
        buf_add(&b->aliases, syllable, strlen(syllable) + 1))
        return fail(b, "out of memory");
    return 0;
}

int prime_dictbuild_add(prime_dictbuild_t *b, const char *key, size_t key_len, const char *text,
                        size_t text_len, unsigned cost)
{
    size_t nsym, ntext;

    if (b->phonetic_done)
        return fail(b, "entries added after finish()");
    if (b->kind == PRIME_DICT_KIND_PHONETIC) {
        nsym = count_syllables(key, key_len);
        if (nsym == 0)
            return fail(b, "bad syllables in key '%.*s'", (int)key_len, key);
    } else if (key_len == 0 || !valid_utf8(key, key_len, &nsym)) {
        return fail(b, "empty or invalid UTF-8 key");
    }
    if (nsym > PRIME_DICT_MAX_KEY_LEN)
        return fail(b, "key longer than %d symbols", PRIME_DICT_MAX_KEY_LEN);
    if (text_len == 0 || !valid_utf8(text, text_len, &ntext))
        return fail(b, "empty or invalid UTF-8 text");
    if (text_len > PRIME_DICT_MAX_TEXT_LEN)
        return fail(b, "text longer than %d bytes", PRIME_DICT_MAX_TEXT_LEN);
    if (cost > 0xffff)
        return fail(b, "cost %u out of range", cost);
    if (b->keybuf.len + key_len > 0xffffffffu || b->textbuf.len + text_len > 0xffffffffu)
        return fail(b, "input too large");
    if (b->nrec == b->caprec) {
        size_t cap = b->caprec ? b->caprec * 2 : 1024;
        record_t *r = realloc(b->rec, cap * sizeof(*r));
        if (!r)
            return fail(b, "out of memory");
        b->rec = r;
        b->caprec = cap;
    }
    record_t *r = &b->rec[b->nrec];
    r->key = (uint32_t)b->keybuf.len;
    r->key_len = (uint32_t)key_len;
    r->text = (uint32_t)b->textbuf.len;
    r->text_len = (uint32_t)text_len;
    r->cost = cost;
    r->pos = (prime_dict_pos_t){0};
    r->seq = (uint32_t)b->nrec;
    if (buf_add(&b->keybuf, key, key_len) || buf_add(&b->textbuf, text, text_len))
        return fail(b, "out of memory");
    b->nrec++;
    return 0;
}

static char *trim(char *s, char *end, char **out_end)
{
    while (s < end && (*s == ' ' || *s == '\t'))
        s++;
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
        end--;
    *out_end = end;
    return s;
}

int prime_dictbuild_load(prime_dictbuild_t *b, const char *src, size_t len, const char *name)
{
    char *copy = malloc(len + 1);
    if (!copy)
        return fail(b, "out of memory");
    memcpy(copy, src, len);
    copy[len] = '\0';

    char *p = copy, *end = copy + len;
    unsigned line = 0;
    if (len >= 3 && memcmp(p, "\xef\xbb\xbf", 3) == 0)
        p += 3;
    while (p < end) {
        char *nl = memchr(p, '\n', (size_t)(end - p));
        char *le = nl ? nl : end;
        char *next = nl ? nl + 1 : end;
        line++;
        if (le > p && le[-1] == '\r')
            le--;
        if (p == le) {
            p = next;
            continue;
        }
        if (p[0] == '#' && (b->kind != PRIME_DICT_KIND_JAPANESE ||
                            (le - p >= 2 && p[1] == '!' && !memchr(p, '\t', le - p)))) {
            if (le - p >= 2 && p[1] == '!') {
                char *eq = memchr(p + 2, '=', (size_t)(le - p - 2));
                if (!eq) {
                    free(copy);
                    return fail(b, "%s:%u: INFO line without '='", name, line);
                }
                char *ke, *ve;
                char *k = trim(p + 2, eq, &ke);
                char *v = trim(eq + 1, le, &ve);
                *ke = '\0';
                *ve = '\0';
                if (prime_dictbuild_info(b, k, v)) {
                    free(copy);
                    return fail(b, "%s:%u: %s", name, line, b->err);
                }
            } else if (le - p >= 2 && p[1] == '~') {
                char *tab = memchr(p + 2, '\t', (size_t)(le - p - 2));
                if (!tab) {
                    free(copy);
                    return fail(b, "%s:%u: alias line without a tab", name, line);
                }
                char *ae, *se;
                char *a = trim(p + 2, tab, &ae);
                char *s = trim(tab + 1, le, &se);
                *ae = '\0';
                *se = '\0';
                if (prime_dictbuild_alias(b, a, s)) {
                    char msg[256];
                    snprintf(msg, sizeof(msg), "%s", b->err);
                    free(copy);
                    return fail(b, "%s:%u: %s", name, line, msg);
                }
            }
            p = next;
            continue;
        }
        char *t1 = memchr(p, '\t', (size_t)(le - p));
        char *t2 = t1 ? memchr(t1 + 1, '\t', (size_t)(le - t1 - 1)) : NULL;
        if (!t1 || !t2) {
            free(copy);
            return fail(b, "%s:%u: expected key<TAB>text<TAB>cost", name, line);
        }
        char *cend;
        *le = '\0';
        unsigned long cost = strtoul(t2 + 1, &cend, 10);
        prime_dict_pos_t pos = {0};
        if (b->kind == PRIME_DICT_KIND_JAPANESE && cend != t2 + 1 && *cend == '\t') {
            char *start = cend + 1;
            unsigned long lid = strtoul(start, &cend, 10);
            if (cend == start || *cend != '\t' || lid > UINT16_MAX) {
                free(copy);
                return fail(b, "%s:%u: bad left POS", name, line);
            }
            start = cend + 1;
            unsigned long rid = strtoul(start, &cend, 10);
            if (cend == start || rid > UINT16_MAX) {
                free(copy);
                return fail(b, "%s:%u: bad right POS", name, line);
            }
            pos = (prime_dict_pos_t){(uint16_t)lid, (uint16_t)rid};
        } else if (b->kind == PRIME_DICT_KIND_JAPANESE) {
            free(copy);
            return fail(b, "%s:%u: missing POS", name, line);
        }
        if (cend == t2 + 1 || *cend != '\0') {
            free(copy);
            return fail(b, "%s:%u: bad cost", name, line);
        }
        if (prime_dictbuild_add(b, p, (size_t)(t1 - p), t1 + 1, (size_t)(t2 - t1 - 1),
                                cost > 0xffffffu ? 0xffffffu : (unsigned)cost)) {
            char msg[256];
            snprintf(msg, sizeof(msg), "%s", b->err);
            free(copy);
            return fail(b, "%s:%u: %s", name, line, msg);
        }
        b->rec[b->nrec - 1].pos = pos;
        p = next;
    }
    free(copy);
    return 0;
}

/* ------------------------------------------------------------- sorting */

static prime_dictbuild_t *g_sort_ctx; /* host tool only: qsort has no user pointer */

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static int cmp_labels(const prime_dictbuild_t *b, const record_t *x, const record_t *y)
{
    const uint16_t *a = b->labels + x->lab, *c = b->labels + y->lab;
    uint32_t n = x->lab_len < y->lab_len ? x->lab_len : y->lab_len;
    for (uint32_t i = 0; i < n; i++) {
        if (a[i] != c[i])
            return a[i] < c[i] ? -1 : 1;
    }
    return (x->lab_len > y->lab_len) - (x->lab_len < y->lab_len);
}

static int cmp_record(const void *pa, const void *pb)
{
    const record_t *x = pa, *y = pb;
    int c = cmp_labels(g_sort_ctx, x, y);
    if (c)
        return c;
    if (x->cost != y->cost)
        return x->cost < y->cost ? -1 : 1;
    return (x->seq > y->seq) - (x->seq < y->seq);
}

/* -------------------------------------------------------- double array */

static int da_grow(prime_dictbuild_t *b, uint32_t need)
{
    if (need <= b->cap)
        return 0;
    uint32_t cap = b->cap ? b->cap : 1024;
    while (cap < need) {
        if (cap > 0x3fffffffu)
            return -1;
        cap *= 2;
    }
    int32_t *nb = realloc(b->base, cap * sizeof(*nb));
    if (nb)
        b->base = nb;
    uint32_t *nc = realloc(b->check, cap * sizeof(*nc));
    if (nc)
        b->check = nc;
    int32_t *nn = realloc(b->fnext, cap * sizeof(*nn));
    if (nn)
        b->fnext = nn;
    int32_t *np = realloc(b->fprev, cap * sizeof(*np));
    if (np)
        b->fprev = np;
    uint16_t *lf = realloc(b->lfirst, cap * sizeof(*lf));
    if (lf)
        b->lfirst = lf;
    uint16_t *ln = realloc(b->lnext, cap * sizeof(*ln));
    if (ln)
        b->lnext = ln;
    if (!nb || !nc || !nn || !np || !lf || !ln)
        return -1;
    for (uint32_t i = b->cap; i < cap; i++) {
        b->base[i] = 0;
        b->check[i] = PRIME_DICT_DA_FREE;
        b->lfirst[i] = 0;
        b->lnext[i] = 0;
        if (i == 0) /* the root is never free */
            continue;
        /* append i to the circular free list */
        if (b->fhead < 0) {
            b->fhead = (int32_t)i;
            b->fnext[i] = b->fprev[i] = (int32_t)i;
        } else {
            int32_t tail = b->fprev[b->fhead];
            b->fnext[tail] = (int32_t)i;
            b->fprev[i] = tail;
            b->fnext[i] = b->fhead;
            b->fprev[b->fhead] = (int32_t)i;
        }
    }
    b->cap = cap;
    return 0;
}

static void da_use(prime_dictbuild_t *b, uint32_t i, uint32_t parent)
{
    b->check[i] = parent;
    int32_t n = b->fnext[i], p = b->fprev[i];
    if (n == (int32_t)i) {
        b->fhead = -1;
    } else {
        b->fnext[p] = n;
        b->fprev[n] = p;
        if (b->fhead == (int32_t)i)
            b->fhead = n;
    }
    if (i > b->used_max)
        b->used_max = i;
}

/* Find a base such that base + labels[i] are all free (labels ascending). */
static int64_t da_find_base(prime_dictbuild_t *b, const uint16_t *labels, uint32_t n)
{
    if (b->fhead < 0 && da_grow(b, b->cap * 2))
        return -1;
    int32_t p = b->fhead;
    for (;;) {
        int64_t base = (int64_t)p - labels[0];
        if (base >= 1) {
            int64_t top = base + labels[n - 1];
            if (top > 0x7ffffff0)
                return -1;
            if (da_grow(b, (uint32_t)top + 1))
                return -1;
            uint32_t i = 1;
            for (; i < n; i++) {
                if (b->check[base + labels[i]] != PRIME_DICT_DA_FREE)
                    break;
            }
            if (i == n)
                return base;
        }
        int32_t next = b->fnext[p];
        if (next == b->fhead) {
            /* Wrapped around: add free cells at the end. */
            uint32_t old = b->cap;
            if (da_grow(b, b->cap * 2))
                return -1;
            next = (int32_t)old;
        }
        p = next;
    }
}

/* Build the subtree of node s for unique keys [lo, hi) at depth d. */
static int da_build(prime_dictbuild_t *b, uint32_t s, uint32_t lo, uint32_t hi, uint32_t d)
{
    /* Distinct labels at depth d (0 = key ends here) and their ranges. */
    uint32_t cap = 32, n = 0;
    uint16_t *lab = malloc(cap * sizeof(*lab));
    uint32_t *start = malloc((cap + 1) * sizeof(*start));
    if (!lab || !start) {
        free(lab);
        free(start);
        return -1;
    }
    for (uint32_t k = lo; k < hi; k++) {
        const record_t *r = &b->rec[b->keyrec[k]];
        uint16_t l = d < r->lab_len ? b->labels[r->lab + d] : 0;
        if (n == 0 || lab[n - 1] != l) {
            if (n == cap) {
                cap *= 2;
                uint16_t *nl = realloc(lab, cap * sizeof(*nl));
                uint32_t *ns = nl ? realloc(start, (cap + 1) * sizeof(*ns)) : NULL;
                if (nl)
                    lab = nl;
                if (ns)
                    start = ns;
                if (!nl || !ns) {
                    free(lab);
                    free(start);
                    return -1;
                }
            }
            lab[n] = l;
            start[n] = k;
            n++;
        }
    }
    start[n] = hi;

    int64_t base = da_find_base(b, lab, n);
    if (base < 0) {
        free(lab);
        free(start);
        return -1;
    }
    b->base[s] = (int32_t)base;
    b->lfirst[s] = (uint16_t)(lab[0] + 1);
    for (uint32_t i = 0; i < n; i++) {
        da_use(b, (uint32_t)base + lab[i], s);
        b->lnext[base + lab[i]] = i + 1 < n ? (uint16_t)(lab[i + 1] + 1) : 0;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t t = (uint32_t)base + lab[i];
        if (lab[i] == 0) {
            b->base[t] = (int32_t)start[i]; /* key index */
        } else if (da_build(b, t, start[i], start[i + 1], d + 1)) {
            free(lab);
            free(start);
            return -1;
        }
    }
    free(lab);
    free(start);
    return 0;
}

/* ------------------------------------------------------------- strings */

typedef struct {
    uint32_t *slot; /* entry index + 1, 0 = empty */
    uint32_t mask;
} strhash_t;

static uint32_t hash_bytes(const char *s, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--) {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h;
}

/* ------------------------------------------------------------ phonetic */

typedef struct {
    const char *s;
    uint32_t len;
} span_t;

static int cmp_span(const void *pa, const void *pb)
{
    const span_t *a = pa, *b = pb;
    uint32_t n = a->len < b->len ? a->len : b->len;
    int c = memcmp(a->s, b->s, n);
    if (c)
        return c;
    return (a->len > b->len) - (a->len < b->len);
}

static size_t put_symbol(char *out, uint32_t index)
{
    return prime_utf8_encode(PRIME_DICT_SYLLABLE_BASE + index, out);
}

/*
 * Collect the syllable inventory, write the SYLL text and rewrite every
 * key from "zhong guo" to its symbols.
 */
static int phonetic_prepare(prime_dictbuild_t *b)
{
    size_t ntok = 0;
    for (size_t i = 0; i < b->nrec; i++)
        ntok += count_syllables(b->keybuf.p + b->rec[i].key, b->rec[i].key_len);
    span_t *tok = malloc((ntok ? ntok : 1) * sizeof(*tok));
    if (!tok)
        return fail(b, "out of memory");
    size_t k = 0;
    for (size_t i = 0; i < b->nrec; i++) {
        const char *s = b->keybuf.p + b->rec[i].key;
        size_t len = b->rec[i].key_len, pos = 0;
        while (pos <= len) {
            size_t start = pos;
            while (pos < len && s[pos] != ' ')
                pos++;
            tok[k].s = s + start;
            tok[k].len = (uint32_t)(pos - start);
            k++;
            pos++;
        }
    }
    qsort(tok, ntok, sizeof(*tok), cmp_span);
    size_t nsyl = 0;
    for (size_t i = 0; i < ntok; i++) {
        if (nsyl == 0 || cmp_span(&tok[nsyl - 1], &tok[i]) != 0)
            tok[nsyl++] = tok[i];
    }
    if (nsyl > 0x1900) { /* U+E000..U+F8FF */
        free(tok);
        return fail(b, "too many syllables (%zu)", nsyl);
    }

    /* Aliases, attached to their syllables' lines. */
    size_t nalias = 0;
    for (size_t pos = 0; pos < b->aliases.len; nalias++) {
        pos += strlen(b->aliases.p + pos) + 1;
        pos += strlen(b->aliases.p + pos) + 1;
    }
    uint32_t *alias_of = malloc((nalias ? nalias : 1) * sizeof(*alias_of));
    const char **alias_text = malloc((nalias ? nalias : 1) * sizeof(*alias_text));
    if (!alias_of || !alias_text) {
        free(tok);
        free(alias_of);
        free(alias_text);
        return fail(b, "out of memory");
    }
    size_t pos = 0;
    for (size_t i = 0; i < nalias; i++) {
        const char *a = b->aliases.p + pos;
        pos += strlen(a) + 1;
        const char *t = b->aliases.p + pos;
        pos += strlen(t) + 1;
        span_t ka = { a, (uint32_t)strlen(a) }, kt = { t, (uint32_t)strlen(t) };
        span_t *fa = bsearch(&ka, tok, nsyl, sizeof(*tok), cmp_span);
        span_t *ft = bsearch(&kt, tok, nsyl, sizeof(*tok), cmp_span);
        if (fa || !ft) {
            int r = fail(b, fa ? "alias '%s' is a syllable" : "alias of unknown syllable '%s'",
                         fa ? a : t);
            free(tok);
            free(alias_of);
            free(alias_text);
            return r;
        }
        alias_of[i] = (uint32_t)(ft - tok);
        alias_text[i] = a;
    }

    b->syll.len = 0;
    for (size_t i = 0; i < nsyl; i++) {
        int bad = buf_add(&b->syll, tok[i].s, tok[i].len);
        for (size_t j = 0; j < nalias && !bad; j++) {
            if (alias_of[j] == i)
                bad = buf_add(&b->syll, " ", 1) ||
                      buf_add(&b->syll, alias_text[j], strlen(alias_text[j]));
        }
        if (bad || buf_add(&b->syll, "\n", 1)) {
            free(tok);
            free(alias_of);
            free(alias_text);
            return fail(b, "out of memory");
        }
    }
    free(alias_of);
    free(alias_text);

    /* Rewrite the keys (tok points into the old key buffer). */
    buf_t keys = { 0 };
    for (size_t i = 0; i < b->nrec; i++) {
        record_t *r = &b->rec[i];
        const char *s = b->keybuf.p + r->key;
        size_t len = r->key_len, p = 0;
        uint32_t off = (uint32_t)keys.len;
        while (p <= len) {
            size_t start = p;
            while (p < len && s[p] != ' ')
                p++;
            span_t key = { s + start, (uint32_t)(p - start) };
            span_t *f = bsearch(&key, tok, nsyl, sizeof(*tok), cmp_span);
            char u[4];
            size_t ul = put_symbol(u, (uint32_t)(f - tok));
            if (buf_add(&keys, u, ul)) {
                free(keys.p);
                free(tok);
                return fail(b, "out of memory");
            }
            p++;
        }
        r->key = off;
        r->key_len = (uint32_t)(keys.len - off);
    }
    free(tok);
    free(b->keybuf.p);
    b->keybuf = keys;
    b->nsyllables = (uint32_t)nsyl;
    b->phonetic_done = true;
    return 0;
}

size_t prime_dictbuild_phonetic_key(const char *syll, size_t syll_size, const char *spelled,
                                    char *buf, size_t size)
{
    size_t out = 0, pos = 0, len = strlen(spelled);
    while (pos <= len) {
        size_t start = pos;
        while (pos < len && spelled[pos] != ' ')
            pos++;
        size_t n = pos - start;
        /* Find the line whose first spelling matches. */
        size_t lp = 0;
        uint32_t index = 0;
        bool found = false;
        while (lp < syll_size) {
            size_t ls = lp;
            while (lp < syll_size && syll[lp] != ' ' && syll[lp] != '\n')
                lp++;
            if (lp - ls == n && n && memcmp(syll + ls, spelled + start, n) == 0) {
                found = true;
                break;
            }
            while (lp < syll_size && syll[lp] != '\n')
                lp++;
            lp++;
            index++;
        }
        if (!found || out + 4 > size)
            return 0;
        out += put_symbol(buf + out, index);
        pos++;
    }
    return out;
}

/* ---------------------------------------------------------------- build */

int prime_dictbuild_finish(prime_dictbuild_t *b, void **out, size_t *out_size)
{
    int ret = -1;
    buf_t file = { 0 }, strs = { 0 }, jp_entries = { 0 };
    strhash_t sh = { 0 };
    uint32_t nentries = 0;

    *out = NULL;
    *out_size = 0;
    b->err[0] = '\0';
    memset(&b->stats, 0, sizeof(b->stats));
    free_build_state(b);
    b->fhead = -1;
    b->used_max = 0;

    if (b->nrec == 0)
        return fail(b, "no entries");
    if (b->kind == PRIME_DICT_KIND_PHONETIC && !b->phonetic_done && phonetic_prepare(b))
        return -1;
    if (b->kind != PRIME_DICT_KIND_PHONETIC && b->aliases.len)
        return fail(b, "syllable aliases in a non-phonetic dictionary");

    /* 1. Alphabet: every code point used in a key. */
    size_t nsym = 0;
    for (size_t i = 0; i < b->nrec; i++)
        nsym += prime_utf8_count(b->keybuf.p + b->rec[i].key, b->rec[i].key_len);
    uint32_t *syms = malloc(nsym * sizeof(*syms));
    b->labels = malloc(nsym * sizeof(*b->labels));
    if (!syms || !b->labels) {
        free(syms);
        fail(b, "out of memory");
        goto out;
    }
    size_t k = 0;
    for (size_t i = 0; i < b->nrec; i++) {
        const char *s = b->keybuf.p + b->rec[i].key;
        size_t pos = 0;
        while (pos < b->rec[i].key_len) {
            uint32_t cp;
            pos += prime_utf8_decode(s + pos, b->rec[i].key_len - pos, &cp);
            syms[k++] = cp;
        }
    }
    qsort(syms, nsym, sizeof(*syms), cmp_u32);
    uint32_t na = 0;
    for (size_t i = 0; i < nsym; i++) {
        if (na == 0 || syms[na - 1] != syms[i])
            syms[na++] = syms[i];
    }
    if (na > PRIME_DICT_MAX_ALPHABET) {
        free(syms);
        fail(b, "alphabet too large (%u symbols)", na);
        goto out;
    }
    b->alphabet = syms;
    b->nalpha = na;

    /* 2. Keys as label sequences. */
    k = 0;
    uint32_t max_key_len = 0;
    for (size_t i = 0; i < b->nrec; i++) {
        record_t *r = &b->rec[i];
        const char *s = b->keybuf.p + r->key;
        size_t pos = 0;
        r->lab = (uint32_t)k;
        while (pos < r->key_len) {
            uint32_t cp;
            pos += prime_utf8_decode(s + pos, r->key_len - pos, &cp);
            uint32_t *f = bsearch(&cp, syms, na, sizeof(*syms), cmp_u32);
            b->labels[k++] = (uint16_t)(f - syms + 1);
        }
        r->lab_len = (uint32_t)(k - r->lab);
        if (r->lab_len > max_key_len)
            max_key_len = r->lab_len;
    }

    /* 3. Sort by key, cost, input order; drop duplicate key/text pairs. */
    g_sort_ctx = b;
    qsort(b->rec, b->nrec, sizeof(*b->rec), cmp_record);
    g_sort_ctx = NULL;

    b->keyrec = malloc((b->nrec + 1) * sizeof(*b->keyrec));
    bool *keep = calloc(b->nrec, sizeof(*keep));
    uint32_t *kidx = malloc((b->nrec + 1) * sizeof(*kidx));
    if (!b->keyrec || !keep || !kidx) {
        free(keep);
        free(kidx);
        fail(b, "out of memory");
        goto out;
    }
    b->nkeys = 0;
    for (size_t i = 0; i < b->nrec; i++) {
        const record_t *r = &b->rec[i];
        bool new_key = i == 0 || cmp_labels(b, &b->rec[i - 1], r) != 0;
        if (new_key) {
            kidx[b->nkeys] = nentries;
            b->keyrec[b->nkeys++] = (uint32_t)i;
        }
        bool dup = false;
        for (size_t j = b->keyrec[b->nkeys - 1]; j < i && !dup; j++) {
            dup = keep[j] && b->rec[j].pos.lid == r->pos.lid &&
                  b->rec[j].pos.rid == r->pos.rid && b->rec[j].text_len == r->text_len &&
                  memcmp(b->textbuf.p + b->rec[j].text, b->textbuf.p + r->text,
                         r->text_len) == 0;
        }
        if (dup) {
            b->stats.dropped++;
            continue;
        }
        keep[i] = true;
        nentries++;
    }
    kidx[b->nkeys] = nentries;

    /* 4. Strings, deduplicated. */
    uint32_t hsize = 1;
    while (hsize < nentries * 2)
        hsize <<= 1;
    sh.slot = calloc(hsize, sizeof(*sh.slot));
    sh.mask = hsize - 1;
    prime_dict_entry_t *ents = calloc(nentries, sizeof(*ents));
    if (!sh.slot || !ents) {
        free(keep);
        free(kidx);
        free(ents);
        fail(b, "out of memory");
        goto out;
    }
    uint32_t e = 0;
    for (size_t i = 0; i < b->nrec; i++) {
        if (!keep[i])
            continue;
        const record_t *r = &b->rec[i];
        const char *t = b->textbuf.p + r->text;
        uint32_t h = hash_bytes(t, r->text_len) & sh.mask;
        uint32_t off = 0;
        for (;;) {
            uint32_t sl = sh.slot[h];
            if (!sl) {
                off = (uint32_t)strs.len;
                if (buf_add(&strs, t, r->text_len)) {
                    free(keep);
                    free(kidx);
                    free(ents);
                    fail(b, "out of memory");
                    goto out;
                }
                /* Slots hold (index + 1) of the first entry with this text. */
                sh.slot[h] = e + 1;
                break;
            }
            const prime_dict_entry_t *o = &ents[sl - 1];
            if (o->text_len == r->text_len && memcmp(strs.p + o->text, t, r->text_len) == 0) {
                off = o->text;
                break;
            }
            h = (h + 1) & sh.mask;
        }
        ents[e].text = off;
        ents[e].text_len = (uint8_t)r->text_len;
        ents[e].cost = (uint16_t)r->cost;
        ents[e].flags = 0;
        if (b->kind == PRIME_DICT_KIND_JAPANESE &&
            (buf_add(&jp_entries, &ents[e], sizeof(ents[e])) ||
             buf_add(&jp_entries, &r->pos, sizeof(r->pos)))) {
            free(keep);
            goto oom;
        }
        e++;
    }
    free(keep);

    /* 5. Double array. */
    if (da_grow(b, 1024) || da_build(b, PRIME_DICT_ROOT, 0, b->nkeys, 0)) {
        free(kidx);
        free(ents);
        fail(b, "double array construction failed (too large?)");
        goto out;
    }
    uint32_t nunits = b->used_max + 1;
    size_t link_size = na <= PRIME_DICT_LINK8_MAX_ALPHABET ? 2 : 4;

    /* 6. Serialize. */
    enum { NSEC_MAX = 12 };
    int nsec = b->kind == PRIME_DICT_KIND_PHONETIC ? 8 : 7;
    if (b->kind == PRIME_DICT_KIND_JAPANESE)
        nsec = NSEC_MAX;
    prime_dict_header_t hdr;
    prime_dict_section_t sec[NSEC_MAX];
    memset(&hdr, 0, sizeof(hdr));
    memset(sec, 0, sizeof(sec));
    memcpy(hdr.magic, PRIME_DICT_MAGIC, PRIME_DICT_MAGIC_LEN);
    hdr.version = PRIME_DICT_VERSION;
    hdr.header_size = PRIME_DICT_HEADER_SIZE;
    hdr.byte_order = PRIME_DICT_BYTE_ORDER;
    hdr.kind = b->kind;
    hdr.section_count = (uint32_t)nsec;
    hdr.section_offset = PRIME_DICT_HEADER_SIZE;
    hdr.key_count = b->nkeys;
    hdr.max_key_len = max_key_len;

    if (buf_add(&file, &hdr, sizeof(hdr)) ||
        buf_add(&file, sec, (size_t)nsec * sizeof(sec[0])))
        goto oom;
    struct {
        uint32_t id;
        const void *p;
        size_t size;
        uint32_t count;
    } parts[NSEC_MAX] = {
        { PRIME_DICT_SEC_INFO, b->info.p, b->info.len, 0 },
        { PRIME_DICT_SEC_ALPH, syms, (size_t)na * 4, na },
        { PRIME_DICT_SEC_TRIE, NULL, (size_t)nunits * sizeof(prime_dict_da_unit_t), nunits },
        { PRIME_DICT_SEC_LINK, NULL, (size_t)nunits * link_size, nunits },
        { PRIME_DICT_SEC_KIDX, kidx, ((size_t)b->nkeys + 1) * 4, b->nkeys + 1 },
        { PRIME_DICT_SEC_ENTR, ents, (size_t)nentries * sizeof(*ents), nentries },
        { PRIME_DICT_SEC_STRS, strs.p, strs.len, 0 },
        { PRIME_DICT_SEC_SYLL, b->syll.p, b->syll.len, 0 },
    };
    for (int i = 0; i < nsec; i++) {
        if (b->kind == PRIME_DICT_KIND_JAPANESE && parts[i].id == PRIME_DICT_SEC_ENTR) {
            parts[i].p = jp_entries.p;
            parts[i].size = jp_entries.len;
        }
        if (i >= 7 && b->kind == PRIME_DICT_KIND_JAPANESE) {
            static const uint32_t ids[] = { PRIME_DICT_SEC_PCST, PRIME_DICT_SEC_CONN,
                PRIME_DICT_SEC_BNDY, PRIME_DICT_SEC_ROMA, PRIME_DICT_SEC_HWID };
            parts[i].id = ids[i - 7];
            parts[i].size = b->grammar_size[i - 7];
            parts[i].p = b->grammar[i - 7];
            parts[i].count = i == 7 ? (uint32_t)(parts[i].size / 4) : 0;
        }
        if (buf_pad(&file, PRIME_DICT_ALIGN))
            goto oom;
        if (file.len + parts[i].size > 0xffffffffu) {
            free(kidx);
            free(ents);
            fail(b, "dictionary larger than 4 GiB");
            goto out;
        }
        sec[i].id = parts[i].id;
        sec[i].offset = (uint32_t)file.len;
        sec[i].size = (uint32_t)parts[i].size;
        sec[i].count = parts[i].count;
        if (parts[i].id == PRIME_DICT_SEC_TRIE) {
            for (uint32_t u = 0; u < nunits; u++) {
                prime_dict_da_unit_t du = { b->base[u], b->check[u] };
                if (u == PRIME_DICT_ROOT)
                    du.check = 0; /* never a child: t == 0 is rejected */
                else if (du.check == PRIME_DICT_DA_FREE)
                    du.base = 0;
                if (buf_add(&file, &du, sizeof(du)))
                    goto oom;
            }
        } else if (parts[i].id == PRIME_DICT_SEC_LINK) {
            for (uint32_t u = 0; u < nunits; u++) {
                bool used = u == PRIME_DICT_ROOT || b->check[u] != PRIME_DICT_DA_FREE;
                uint16_t f = used ? b->lfirst[u] : 0, x = used ? b->lnext[u] : 0;
                if (link_size == 2) {
                    prime_dict_link8_t l8 = { (uint8_t)f, (uint8_t)x };
                    if (buf_add(&file, &l8, sizeof(l8)))
                        goto oom;
                } else {
                    prime_dict_link16_t l16 = { f, x };
                    if (buf_add(&file, &l16, sizeof(l16)))
                        goto oom;
                }
            }
        } else if (parts[i].size && buf_add(&file, parts[i].p, parts[i].size)) {
            goto oom;
        }
    }
    hdr.file_size = (uint32_t)file.len;
    memcpy(file.p, &hdr, sizeof(hdr));
    memcpy(file.p + PRIME_DICT_HEADER_SIZE, sec, (size_t)nsec * sizeof(sec[0]));
    hdr.checksum = prime_crc32(0, file.p, file.len);
    memcpy(file.p, &hdr, sizeof(hdr));
    free(kidx);
    free(ents);
    kidx = NULL;
    ents = NULL;

    /* 7. Check with the runtime reader: every key must be found. */
    {
        prime_dict_t d;
        prime_status_t st = prime_dict_open(&d, file.p, file.len, PRIME_DICT_OPEN_VERIFY_CHECKSUM);
        if (st != PRIME_OK) {
            fail(b, "self-check: prime_dict_open() failed (%d)", st);
            goto out;
        }
        for (uint32_t i = 0; i < b->nkeys; i++) {
            const record_t *r = &b->rec[b->keyrec[i]];
            uint32_t ki;
            if (!prime_dict_lookup(&d, b->keybuf.p + r->key, r->key_len, &ki) || ki != i) {
                fail(b, "self-check: key %u not found", i);
                goto out;
            }
        }
    }

    b->stats.keys = b->nkeys;
    b->stats.entries = nentries;
    b->stats.alphabet = na;
    b->stats.units = nunits;
    for (uint32_t u = 0; u < nunits; u++)
        b->stats.used_units += b->check[u] != PRIME_DICT_DA_FREE;
    b->stats.used_units++; /* the root */
    b->stats.strings_size = (uint32_t)strs.len;
    b->stats.syllables = b->nsyllables;

    *out = file.p;
    *out_size = file.len;
    file.p = NULL;
    ret = 0;
    goto out;

oom:
    free(kidx);
    free(ents);
    fail(b, "out of memory");
out:
    free(jp_entries.p);
    free(file.p);
    free(strs.p);
    free(sh.slot);
    free_build_state(b);
    return ret;
}
