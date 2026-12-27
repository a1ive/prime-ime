/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Phonetic engine (plan.md §3.2): syllable-based input methods such as
 * Pinyin (and later Zhuyin, Jyutping). The dictionary is a phonetic *.dict:
 * keys are syllable sequences, the syllable inventory is its SYLL section.
 *
 *   input letters
 *     -> syllable graph: at every input position, the syllables that can
 *        start there (complete spellings, corrections, abbreviations, and
 *        at the end of the input, completions)
 *     -> lattice: every dictionary word along every path of the graph,
 *        found by walking the trie and the graph together
 *     -> Viterbi: the cheapest sequence of words over the whole input
 *        (word costs are 500 * -ln p, plus the penalties of the spellings
 *        used)
 *     -> candidates: the best sentence, then the words starting at the
 *        first unconverted position, longest input first, cheapest first.
 *
 * Selecting a candidate that covers only part of the input converts that
 * part; the rest stays in composition until all of it is converted, then
 * the whole text is committed (Smart ABC / Rime style).
 *
 * Method options ([phonetic] section):
 *
 *   double_pinyin         = false   ; fixed pairs from [initials], [finals],
 *                                   ; [syllables]; no abbreviation/correction
 *   abbreviation          = true    ; an initial stands for its syllables
 *                                   ; (zg -> 中国)
 *   abbreviation_initials = zh ch sh ; initials of more than one letter
 *   completion            = true    ; the last, unfinished syllable may be
 *                                   ; any syllable it starts (zhongg -> 中国)
 *   correction            = true    ; accept the SYLL alternative spellings
 *   fuzzy                 = false   ; full pinyin only, [fuzzy_*] rules
 *   fuzzy_penalty         = 1100     ; charged per substitution
 *   abbreviation_penalty  = 1151    ; costs added per syllable (500 * -ln p:
 *   completion_penalty    = 1498    ; p = 0.1 and 0.05 as in Rime; corrections
 *   correction_penalty    = 500     ; such as lue / nue are ordinary typing)
 *   page_prev_keys        = -
 *   page_next_keys        = =
 *   delimiters            = 3467    ; more keys that separate syllables like '
 *                                   ; (Zhuyin tones); kept as typed for display
 *   space_delimiter       = false   ; Space right after a syllable separates
 *                                   ; it (Zhuyin first tone) instead of
 *                                   ; converting
 *
 * Keys while composing: characters of the input alphabet extend the input
 * even when a key binding exists for them (Zhuyin digits; Shift+digit still
 * selects), ' and the delimiters separate syllables; convert (Space)
 * selects the highlighted candidate; select_1..9 select from the current
 * page; commit (Enter) commits the converted text and the rest of the input
 * as shown ([preedit] mapping); cancel (Esc) discards; Backspace deletes the
 * last letter, or undoes the last selection when no letter is left after
 * it; any other character commits the composition (highlighted candidate,
 * then the best sentence for the rest) and is then typed itself (or its
 * [punct] mapping).
 *
 * All arithmetic is integer; working memory is allocated per context on
 * first use and released with the context.
 */
#include <stdlib.h>
#include <string.h>

#include "prime_internal.h"
#include "double_pinyin.h"
#include "fuzzy_pinyin.h"
#include "../mixed/mixed.h"
#include "prime_utf8.h"

#define PH_MAX_INPUT 64       /* bytes of input (syllable boundaries fit a uint64) */
#define PH_MAX_TOKENS 16      /* syllable graph edges per position */
#define PH_MAX_INITIALS 8
#define PH_INF 0xffffffffu
#define PH_FALLBACK_COST 12000u /* a letter no syllable explains */
#define PH_DFS_BUDGET 40000u    /* trie steps per lattice start position */
#define PH_POOL_MAX 8192u       /* words collected for the candidate list */
#define PH_DELIMITER '\''

typedef struct ph_spelling {
    const char *s;
    uint16_t len;
    uint16_t label;
    bool alias;
} ph_spelling_t;

typedef struct ph_opts {
    /* Syllables in label order (= spelling order): label i + 1. */
    const char **syl;
    uint8_t *syl_len;
    uint32_t nsyl;
    /* Every spelling (syllables and aliases), sorted, for exact matches. */
    ph_spelling_t *sp;
    uint32_t nsp;
    uint32_t max_len;
    bool code_char[128];
    bool double_pinyin;
    dp_map_t *pairs;
    bool fuzzy;
    uint32_t fuzzy_penalty;
    fuzzy_map_t *fuzzy_map;

    bool delimiter[128];  /* typed keys that separate syllables, as ' does */
    bool space_delimiter; /* Space right after a syllable separates it */
    bool shifted_select;  /* Shift+1..9 on the Dachen (US) key layout */
    mixed_opts_t mixed;
    bool abbreviation, completion, correction;
    char initials[PH_MAX_INITIALS][4];
    uint32_t ninitials;
    uint32_t abbrev_penalty, completion_penalty, correction_penalty;
    char page_prev_keys[8];
    char page_next_keys[8];
} ph_opts_t;

/* A syllable graph edge: labels lo..hi from pos to end. */
typedef struct ph_token {
    uint8_t end;
    uint16_t lo, hi;
    uint16_t penalty;
    uint8_t type;        /* PH_FULL, PH_COMPLETION, PH_ABBREV */
    uint8_t quality;
} ph_token_t;

/* Spelling types, best first (librime SpellingType). */
enum { PH_FULL, PH_COMPLETION, PH_ABBREV, PH_UNREACHED };

/* Best word between two positions. */
typedef struct ph_edge {
    const char *text;
    uint32_t cost;       /* PH_INF = none */
    uint16_t text_len;
    uint8_t quality;
    uint64_t bounds;     /* syllable ends inside the input */
} ph_edge_t;

typedef struct ph_cand {
    const char *text;
    uint32_t cost;
    uint16_t text_len;
    uint8_t end, quality;
} ph_cand_t;

typedef struct ph_state {
    char input[PH_MAX_INPUT + 1];
    char typed[PH_MAX_INPUT + 1]; /* as typed: the tone key where input has ' */
    uint32_t len;
    uint32_t consumed;           /* converted input [0, consumed) */
    prime_buf_t selected;        /* text of the converted input */
    struct {
        uint8_t consumed;
        uint32_t text_len;
    } undo[PH_MAX_INPUT];
    uint32_t nundo;

    ph_token_t tok[PH_MAX_INPUT][PH_MAX_TOKENS];
    uint8_t ntok[PH_MAX_INPUT];
    ph_edge_t edge[PH_MAX_INPUT + 1][PH_MAX_INPUT + 1];
    uint32_t dp[PH_MAX_INPUT + 1];
    uint8_t from[PH_MAX_INPUT + 1];
    uint64_t path_bounds;
    uint8_t sentence_quality, graph_type;
    bool word_prefix; /* a single dictionary path spans the remaining input */
    mixed_state_t *mixed;

    ph_cand_t *pool;
    uint32_t npool;
    uint32_t *seen;              /* open-addressing set of pool indexes + 1 */
    prime_buf_t sentence;
    prime_buf_t preedit;

    /* Lattice walk. */
    uint32_t start;
    bool collect;
    uint32_t budget;

    /* Learned candidates, copied: the user dictionary may change (another
     * context learns) while the candidates are still shown. */
    char learned[PRIME_USER_MAX_HITS][PRIME_USER_MAX_TEXT];
    uint8_t learned_len[PRIME_USER_MAX_HITS];
} ph_state_t;

static const ph_opts_t *opts(const prime_context_t *c)
{
    return c->method->data;
}

static ph_state_t *S(prime_context_t *c)
{
    return c->estate;
}

/* --------------------------------------------------------- options */

static int span_cmp(const char *a, size_t an, const char *b, size_t bn)
{
    size_t n = an < bn ? an : bn;
    int r = memcmp(a, b, n);
    if (r)
        return r;
    return (an > bn) - (an < bn);
}

static int sp_cmp(const void *pa, const void *pb)
{
    const ph_spelling_t *a = pa, *b = pb;
    int r = span_cmp(a->s, a->len, b->s, b->len);
    if (r)
        return r;
    return (int)a->alias - (int)b->alias;
}

static void ph_method_fini(prime_method_t *m)
{
    ph_opts_t *o = m->data;
    if (!o)
        return;
    prime_free(m->engine, o->mixed.reverse);
    prime_free(m->engine, o->pairs);
    prime_free(m->engine, o->fuzzy_map);
    prime_free(m->engine, o->syl);
    prime_free(m->engine, o->syl_len);
    prime_free(m->engine, o->sp);
    prime_free(m->engine, o);
    m->data = NULL;
}

static prime_status_t ph_method_init(prime_method_t *m)
{
    const prime_dict_t *d = &m->dict;
    if (d->kind != PRIME_DICT_KIND_PHONETIC || !d->syllables)
        return PRIME_E_FORMAT;

    ph_opts_t *o = prime_alloc(m->engine, sizeof(*o));
    if (!o)
        return PRIME_E_NOMEM;
    memset(o, 0, sizeof(*o));
    m->data = o;
    if (m->table_file) {
        const prime_dict_t *table = &m->table_file->dict;
        if (table->kind != PRIME_DICT_KIND_TABLE) {
            ph_method_fini(m);
            return PRIME_E_FORMAT;
        }
        o->mixed.max_length = table->max_key_len;
        o->mixed.limit = 30;
        o->mixed.completion = true;
    }
    o->abbreviation = true;
    o->completion = true;
    o->correction = true;
    o->fuzzy_penalty = 1100;
    o->abbrev_penalty = 1151;     /* 500 * ln 10 */
    o->completion_penalty = 1498; /* 500 * ln 20 */
    o->correction_penalty = 500;  /* 500 * ln 2.7: lue / nue are common */
    memcpy(o->initials[0], "zh", 3);
    memcpy(o->initials[1], "ch", 3);
    memcpy(o->initials[2], "sh", 3);
    o->ninitials = 3;
    memcpy(o->page_prev_keys, "-", 2);
    memcpy(o->page_next_keys, "=", 2);
    o->delimiter[PH_DELIMITER] = true;

    /* SYLL was validated by prime_dict_open(): one line per label, words
     * of spelling characters separated by single spaces. */
    uint32_t nwords = 0;
    for (uint32_t i = 0; i < d->syllables_size; i++)
        nwords += d->syllables[i] == ' ' || d->syllables[i] == '\n';
    o->nsyl = d->alphabet_count;
    o->syl = prime_alloc(m->engine, o->nsyl * sizeof(*o->syl));
    o->syl_len = prime_alloc(m->engine, o->nsyl);
    o->sp = prime_alloc(m->engine, nwords * sizeof(*o->sp));
    if (!o->syl || !o->syl_len || !o->sp) {
        ph_method_fini(m);
        return PRIME_E_NOMEM;
    }
    uint32_t label = 1, pos = 0;
    bool first = true;
    while (pos < d->syllables_size && o->nsp < nwords) {
        uint32_t start = pos;
        while (d->syllables[pos] != ' ' && d->syllables[pos] != '\n')
            pos++;
        ph_spelling_t *s = &o->sp[o->nsp++];
        s->s = d->syllables + start;
        s->len = (uint16_t)(pos - start);
        s->label = (uint16_t)label;
        s->alias = !first;
        if (first) {
            o->syl[label - 1] = s->s;
            o->syl_len[label - 1] = (uint8_t)s->len;
        }
        if (s->len > o->max_len)
            o->max_len = s->len;
        for (uint32_t k = 0; k < s->len; k++)
            o->code_char[(unsigned char)s->s[k]] = true;
        first = d->syllables[pos] == '\n';
        if (first)
            label++;
        pos++;
    }
    qsort(o->sp, o->nsp, sizeof(*o->sp), sp_cmp);
    return PRIME_OK;
}

static bool ph_method_option(prime_method_t *m, prime_span_t key, prime_span_t value)
{
    ph_opts_t *o = m->data;
    uint32_t n;

    if (m->table_file && prime_mixed_option(&o->mixed, key, value))
        return true;
    if (!m->table_file && prime_span_eq(key, "double_pinyin"))
        return prime_span_bool(value, &o->double_pinyin);
    if (prime_span_eq(key, "abbreviation"))
        return prime_span_bool(value, &o->abbreviation);
    if (prime_span_eq(key, "completion"))
        return prime_span_bool(value, &o->completion);
    if (prime_span_eq(key, "correction"))
        return prime_span_bool(value, &o->correction);
    if (prime_span_eq(key, "fuzzy"))
        return prime_span_bool(value, &o->fuzzy);
    uint32_t *penalty = prime_span_eq(key, "abbreviation_penalty") ? &o->abbrev_penalty
                        : prime_span_eq(key, "completion_penalty") ? &o->completion_penalty
                        : prime_span_eq(key, "fuzzy_penalty") ? &o->fuzzy_penalty
                        : prime_span_eq(key, "correction_penalty") ? &o->correction_penalty
                                                                   : NULL;
    if (penalty) {
        if (!prime_span_uint(value, &n) || n > 65535)
            return false;
        *penalty = n;
        return true;
    }
    if (prime_span_eq(key, "abbreviation_initials")) {
        o->ninitials = 0;
        size_t pos = 0;
        while (pos < value.len) {
            while (pos < value.len && (value.ptr[pos] == ' ' || value.ptr[pos] == ','))
                pos++;
            size_t start = pos;
            while (pos < value.len && value.ptr[pos] != ' ' && value.ptr[pos] != ',')
                pos++;
            if (pos == start)
                break;
            if (pos - start > 3 || o->ninitials == PH_MAX_INITIALS)
                return false;
            memcpy(o->initials[o->ninitials], value.ptr + start, pos - start);
            o->initials[o->ninitials][pos - start] = '\0';
            o->ninitials++;
        }
        return true;
    }
    if (prime_span_eq(key, "delimiters")) {
        /* Extra separators such as Zhuyin tone keys; not syllable spellings. */
        for (size_t i = 0; i < value.len; i++) {
            unsigned char ch = (unsigned char)value.ptr[i];
            if (ch <= 0x20 || ch >= 0x7f || o->code_char[ch])
                return false;
        }
        for (size_t i = 0; i < value.len; i++)
            o->delimiter[(unsigned char)value.ptr[i]] = true;
        return true;
    }
    if (prime_span_eq(key, "space_delimiter"))
        return prime_span_bool(value, &o->space_delimiter);
    if (prime_span_eq(key, "shifted_select"))
        return prime_span_bool(value, &o->shifted_select);
    if (prime_span_eq(key, "page_prev_keys") || prime_span_eq(key, "page_next_keys")) {
        char *dst = key.ptr[5] == 'p' ? o->page_prev_keys : o->page_next_keys;
        if (value.len >= sizeof(o->page_prev_keys))
            return false;
        prime_span_copy(value, dst, sizeof(o->page_prev_keys));
        return true;
    }
    return false;
}

static prime_status_t ph_method_configure(prime_method_t *m, prime_span_t ini)
{
    ph_opts_t *o = m->data;
    if (!o->double_pinyin) {
        if (!o->fuzzy || strcmp(m->id, "pinyin") || m->table_file)
            return PRIME_OK;
        prime_status_t st = fuzzy_build(m, ini, o->syl, o->syl_len, o->fuzzy_penalty,
                                        &o->fuzzy_map);
        if (st == PRIME_OK && o->fuzzy_map) {
            for (uint32_t i = 0; i < o->fuzzy_map->count; i++) {
                const fuzzy_entry_t *e = &o->fuzzy_map->entries[i];
                for (uint32_t k = 0; k < e->len; k++)
                    o->code_char[(unsigned char)e->spelling[k]] = true;
            }
        }
        return st;
    }
    prime_status_t st = dp_build(m, ini, o->syl, o->syl_len, PH_MAX_TOKENS, &o->pairs);
    if (st != PRIME_OK)
        return st;
    /* Keep only the two-key index. The shared dictionary remains untouched. */
    prime_free(m->engine, o->syl);
    prime_free(m->engine, o->syl_len);
    prime_free(m->engine, o->sp);
    o->syl = NULL;
    o->syl_len = NULL;
    o->sp = NULL;
    return PRIME_OK;
}

/* ------------------------------------------------- syllable graph */

/* Labels of the syllables spelled with this prefix: [*lo, *hi]. */
static bool prefix_range(const ph_opts_t *o, const char *p, size_t n, uint32_t *lo,
                         uint32_t *hi)
{
    uint32_t a = 0, b = o->nsyl;
    while (a < b) { /* first syllable >= p */
        uint32_t mid = a + (b - a) / 2;
        if (span_cmp(o->syl[mid], o->syl_len[mid], p, n) < 0)
            a = mid + 1;
        else
            b = mid;
    }
    uint32_t first = a;
    b = o->nsyl;
    while (a < b) { /* first syllable not starting with p */
        uint32_t mid = a + (b - a) / 2;
        if (o->syl_len[mid] >= n && memcmp(o->syl[mid], p, n) == 0)
            a = mid + 1;
        else
            b = mid;
    }
    if (a == first)
        return false;
    *lo = first + 1;
    *hi = a;
    return true;
}

static bool is_initial(const ph_opts_t *o, const char *p, size_t n)
{
    if (n == 1)
        return true;
    for (uint32_t i = 0; i < o->ninitials; i++) {
        if (strlen(o->initials[i]) == n && memcmp(o->initials[i], p, n) == 0)
            return true;
    }
    return false;
}

static void add_token(ph_state_t *s, uint32_t pos, uint32_t end, uint32_t lo, uint32_t hi,
                      uint32_t penalty, uint8_t type, uint8_t quality)
{
    if (lo > hi || s->ntok[pos] >= PH_MAX_TOKENS)
        return;
    ph_token_t *t = &s->tok[pos][s->ntok[pos]++];
    t->end = (uint8_t)end;
    t->lo = (uint16_t)lo;
    t->hi = (uint16_t)hi;
    t->penalty = (uint16_t)penalty;
    t->type = type;
    t->quality = quality;
}

static uint32_t skip_delims(const ph_state_t *s, uint32_t pos)
{
    while (pos < s->len && s->input[pos] == PH_DELIMITER)
        pos++;
    return pos;
}

/*
 * Rime's syllable graph pruning (librime algo/syllabifier.cc): a path's
 * type is its worst spelling type; spellings worse than the best path to
 * the end of the input are dropped, and so are edges that cannot reach the
 * end. Without this, "nihao" would also offer 你好啊 (ni + h(ao) + a), and
 * "ni" would offer 年 (completion nian). Only applies when the graph
 * reaches the end; otherwise everything is kept and the lattice passes
 * unexplained letters through.
 */
static void prune_graph(ph_state_t *s)
{
    uint8_t best[PH_MAX_INPUT + 1]; /* best path type to each position */
    bool good[PH_MAX_INPUT + 1];
    uint32_t first = skip_delims(s, s->consumed);

    memset(best, PH_UNREACHED, sizeof(best));
    best[first] = 0;
    for (uint32_t pos = first; pos < s->len; pos++) {
        if (best[pos] == PH_UNREACHED)
            continue;
        for (uint32_t i = 0; i < s->ntok[pos]; i++) {
            const ph_token_t *t = &s->tok[pos][i];
            uint32_t e = skip_delims(s, t->end);
            uint8_t type = best[pos] > t->type ? best[pos] : t->type;
            if (type < best[e])
                best[e] = type;
        }
    }
    s->graph_type = best[s->len];
    if (best[s->len] == PH_UNREACHED)
        return;
    uint8_t last = best[s->len];
    memset(good, 0, sizeof(good));
    good[s->len] = true;
    for (uint32_t pos = s->len; pos-- > first;) {
        uint32_t kept = 0;
        if (best[pos] <= last) {
            for (uint32_t i = 0; i < s->ntok[pos]; i++) {
                const ph_token_t *t = &s->tok[pos][i];
                if (good[skip_delims(s, t->end)] && t->type <= last)
                    s->tok[pos][kept++] = *t;
            }
        }
        s->ntok[pos] = (uint8_t)kept;
        good[pos] = kept > 0;
    }
}

/* Pair from the first unconverted key or an explicit separator. An invalid
 * pair passes through without shifting the boundaries of later syllables. */
static void build_pairs(const ph_opts_t *o, ph_state_t *s)
{
    for (uint32_t pos = s->consumed; pos < s->len;) {
        if (s->input[pos] == PH_DELIMITER) {
            pos++;
            continue;
        }
        bool partial = pos + 1 == s->len;
        if ((!partial && s->input[pos + 1] == PH_DELIMITER) || (partial && !o->completion)) {
            pos++;
            continue;
        }
        uint32_t end = pos + (partial ? 1 : 2);
        const dp_range_t *r = dp_lookup(o->pairs, s->input[pos], partial ? 0 : s->input[pos + 1]);
        if (r) {
            uint16_t key = r->key;
            for (; r < o->pairs->ranges + o->pairs->count && r->key == key; r++)
                add_token(s, pos, end, r->lo, r->hi, partial ? o->completion_penalty : 0,
                          partial ? PH_COMPLETION : PH_FULL, partial ? MIX_COMPLETED : MIX_FULL);
        }
        pos = end;
    }
}

/* Reserve the existing per-position budget for ordinary tokens first.
 * A fuzzy spelling consumes the typed bytes, even if the label is longer. */
static void add_fuzzy(const fuzzy_map_t *map, ph_state_t *s, uint32_t pos)
{
    const char *p = s->input + pos;
    uint32_t first = s->ntok[pos];
    for (uint32_t n = 1; n <= map->max_len && pos + n <= s->len; n++) {
        if (p[n - 1] == PH_DELIMITER)
            break;
        const fuzzy_entry_t *e = fuzzy_lookup(map, p, n);
        for (; e < map->entries + map->count && e->len == n && !memcmp(e->spelling, p, n); e++) {
            /* Keep the cheapest alternatives first, longest spelling on ties. */
            uint32_t i = first;
            while (i < s->ntok[pos] && (s->tok[pos][i].penalty < e->penalty ||
                   (s->tok[pos][i].penalty == e->penalty && s->tok[pos][i].end >= pos + n)))
                i++;
            if (i == PH_MAX_TOKENS)
                continue;
            if (s->ntok[pos] < PH_MAX_TOKENS)
                s->ntok[pos]++;
            for (uint32_t j = s->ntok[pos] - 1; j > i; j--)
                s->tok[pos][j] = s->tok[pos][j - 1];
            s->tok[pos][i] = (ph_token_t){ (uint8_t)(pos + n), e->label, e->label,
                                           e->penalty, PH_FULL, MIX_CORRECTED };
        }
    }
}

static void build_graph(const ph_opts_t *o, ph_state_t *s)
{
    memset(s->ntok, 0, sizeof(s->ntok));
    if (o->pairs) {
        build_pairs(o, s);
        prune_graph(s);
        return;
    }
    for (uint32_t pos = s->consumed; pos < s->len; pos++) {
        if (s->input[pos] == PH_DELIMITER)
            continue;
        for (uint32_t n = 1; n <= o->max_len && pos + n <= s->len; n++) {
            const char *p = s->input + pos;
            if (p[n - 1] == PH_DELIMITER)
                break;
            /* Exact spellings: syllables, then aliases. */
            uint32_t a = 0, b = o->nsp;
            while (a < b) {
                uint32_t mid = a + (b - a) / 2;
                if (span_cmp(o->sp[mid].s, o->sp[mid].len, p, n) < 0)
                    a = mid + 1;
                else
                    b = mid;
            }
            uint32_t exact = 0; /* label of the syllable spelled p */
            for (; a < o->nsp && o->sp[a].len == n && memcmp(o->sp[a].s, p, n) == 0; a++) {
                if (!o->sp[a].alias) {
                    exact = o->sp[a].label;
                    add_token(s, pos, pos + n, exact, exact, 0, PH_FULL, MIX_FULL);
                } else if (o->correction) {
                    add_token(s, pos, pos + n, o->sp[a].label, o->sp[a].label,
                              o->correction_penalty, PH_FULL, MIX_CORRECTED);
                }
            }
            /* Prefixes: abbreviations anywhere, completions at the end (a
             * prefix at the end is the syllable being typed). */
            bool abbrev = o->abbreviation && is_initial(o, p, n);
            bool complete = o->completion && pos + n == s->len;
            uint32_t lo, hi;
            if ((abbrev || complete) && prefix_range(o, p, n, &lo, &hi)) {
                if (exact == lo)
                    lo++; /* p itself is already a token */
                add_token(s, pos, pos + n, lo, hi,
                          abbrev ? o->abbrev_penalty : o->completion_penalty,
                          complete ? PH_COMPLETION : PH_ABBREV,
                          abbrev ? MIX_ABBREV : MIX_COMPLETED);
            }
        }
        if (o->fuzzy_map)
            add_fuzzy(o->fuzzy_map, s, pos);
    }
    prune_graph(s);
}

/* ---------------------------------------------------------- lattice */

static void pool_add(ph_state_t *s, const char *text, uint32_t len, uint32_t cost,
                     uint32_t end, uint8_t quality)
{
    if (s->npool >= PH_POOL_MAX)
        return;
    ph_cand_t *k = &s->pool[s->npool++];
    k->text = text;
    k->text_len = (uint16_t)len;
    k->cost = cost;
    k->end = (uint8_t)end;
    k->quality = quality;
}

static void found_word(prime_context_t *c, uint32_t key, uint32_t end, uint32_t cost,
                       uint64_t bounds, uint8_t quality)
{
    ph_state_t *s = S(c);
    const prime_dict_t *d = &c->method->dict;
    uint32_t first, n = prime_dict_key_entries(d, key, &first);
    prime_dict_entry_view_t e;

    if (!n || !prime_dict_entry(d, first, &e))
        return;
    /* Entries are sorted by cost: the first is the lattice edge. */
    ph_edge_t *g = &s->edge[s->start][end];
    if (cost + e.cost < g->cost) {
        g->cost = cost + e.cost;
        g->text = e.text;
        g->text_len = (uint16_t)e.text_len;
        g->bounds = bounds;
        g->quality = quality;
    }
    if (!s->collect)
        return;
    for (uint32_t i = 0; i < n; i++) {
        if (!prime_dict_entry(d, first + i, &e))
            break;
        pool_add(s, e.text, (uint32_t)e.text_len, cost + e.cost, end, quality);
    }
}

static void walk(prime_context_t *c, uint32_t pos, uint32_t node, uint32_t cost,
                 uint64_t bounds, uint32_t depth, uint8_t quality);

static void walk_child(prime_context_t *c, const ph_token_t *t, uint32_t child, uint32_t cost,
                       uint64_t bounds, uint32_t depth, uint8_t quality)
{
    ph_state_t *s = S(c);
    const prime_dict_t *d = &c->method->dict;
    uint32_t key;
    uint32_t next = skip_delims(s, t->end);

    if (t->end < 64)
        bounds |= (uint64_t)1 << t->end;
    if (s->collect && next == s->len)
        s->word_prefix = true;
    cost += t->penalty;
    if (t->quality > quality)
        quality = t->quality;
    if (prime_dict_node_key(d, child, &key))
        found_word(c, key, next, cost, bounds, quality);
    if (next < s->len && depth + 1 < d->max_key_len)
        walk(c, next, child, cost, bounds, depth + 1, quality);
}

/* Follow every token at pos from trie node. */
static void walk(prime_context_t *c, uint32_t pos, uint32_t node, uint32_t cost,
                 uint64_t bounds, uint32_t depth, uint8_t quality)
{
    ph_state_t *s = S(c);
    const prime_dict_t *d = &c->method->dict;

    for (uint32_t i = 0; i < s->ntok[pos]; i++) {
        const ph_token_t *t = &s->tok[pos][i];
        if (node == PRIME_DICT_ROOT || t->hi - t->lo < 8) {
            for (uint32_t l = t->lo; l <= t->hi; l++) {
                if (!s->budget)
                    return;
                s->budget--;
                uint32_t child = prime_dict_step_label(d, node, l);
                if (child != PRIME_DICT_NODE_NONE)
                    walk_child(c, t, child, cost, bounds, depth, quality);
            }
        } else {
            prime_dict_iter_t it;
            uint32_t l, child;
            prime_dict_iter_init(d, &it, node);
            while (prime_dict_iter_next(d, &it, &l, &child)) {
                if (!s->budget)
                    return;
                s->budget--;
                if (l > t->hi)
                    break;
                if (l >= t->lo)
                    walk_child(c, t, child, cost, bounds, depth, quality);
            }
        }
    }
}

/* Lattice over [consumed, len) and the best path through it. */
static void build_lattice(prime_context_t *c)
{
    ph_state_t *s = S(c);
    uint32_t first = skip_delims(s, s->consumed);

    for (uint32_t i = first; i <= s->len; i++) {
        for (uint32_t j = i; j <= s->len; j++)
            s->edge[i][j].cost = PH_INF;
    }
    s->npool = 0;
    s->word_prefix = false;
    for (uint32_t i = first; i < s->len; i++) {
        if (s->input[i] == PH_DELIMITER)
            continue;
        s->start = i;
        s->collect = i == first;
        s->budget = PH_DFS_BUDGET;
        walk(c, i, PRIME_DICT_ROOT, 0, 0, 0, MIX_FULL);
        /* A letter no word explains passes through as itself. */
        bool any = false;
        for (uint32_t j = i + 1; j <= s->len && !any; j++)
            any = s->edge[i][j].cost != PH_INF;
        if (!any) {
            uint32_t j = skip_delims(s, i + 1);
            ph_edge_t *g = &s->edge[i][j];
            const prime_display_t *dp = &c->method->display;
            unsigned char key = (unsigned char)s->input[i];
            g->text = s->input + i;
            g->text_len = 1;
            if (key > 0x20 && key < 0x7f && dp->len[key - 0x21]) {
                g->text = dp->text[key - 0x21]; /* as shown: a Zhuyin symbol */
                g->text_len = dp->len[key - 0x21];
            }
            g->cost = PH_FALLBACK_COST;
            g->quality = MIX_RAW;
            g->bounds = i + 1 < 64 ? (uint64_t)1 << (i + 1) : 0;
            if (s->collect)
                pool_add(s, g->text, g->text_len, g->cost, j, MIX_RAW);
        }
    }

    /* Viterbi over positions (edges only go forward). */
    for (uint32_t i = first; i <= s->len; i++)
        s->dp[i] = PH_INF;
    s->dp[first] = 0;
    for (uint32_t i = first; i < s->len; i++) {
        if (s->dp[i] == PH_INF)
            continue;
        for (uint32_t j = i + 1; j <= s->len; j++) {
            const ph_edge_t *g = &s->edge[i][j];
            if (g->cost == PH_INF)
                continue;
            uint32_t v = s->dp[i] + g->cost;
            if (v < s->dp[j]) {
                s->dp[j] = v;
                s->from[j] = (uint8_t)i;
            }
        }
    }

    /* Sentence text and syllable boundaries of the best path. */
    uint32_t stack[PH_MAX_INPUT + 1], n = 0;
    s->sentence.len = 0;
    s->path_bounds = 0;
    s->sentence_quality = MIX_FULL;
    if (s->len > first && s->dp[s->len] != PH_INF) {
        for (uint32_t j = s->len; j > first; j = s->from[j])
            stack[n++] = j;
        while (n) {
            uint32_t j = stack[--n];
            const ph_edge_t *g = &s->edge[s->from[j]][j];
            if (!prime_buf_append(c->engine, &s->sentence, g->text, g->text_len)) {
                c->oom = true;
                return;
            }
            s->path_bounds |= g->bounds;
            if (g->quality > s->sentence_quality)
                s->sentence_quality = g->quality;
        }
    }
}

/* ------------------------------------------------------ candidates */

static int cand_cmp(const void *pa, const void *pb)
{
    const ph_cand_t *a = pa, *b = pb;
    if (a->end != b->end)
        return a->end > b->end ? -1 : 1;
    if (a->cost != b->cost)
        return a->cost < b->cost ? -1 : 1;
    /* Stable enough: equal costs keep text order. */
    return span_cmp(a->text, a->text_len, b->text, b->text_len);
}

static void add_unique(prime_context_t *c, const char *text, uint32_t len, uint32_t cost,
                       uint32_t end, uint8_t quality)
{
    ph_state_t *s = S(c);
    if (prime_ctx_add_unique(c, s->seen, s->mixed != NULL, text, len, cost, end) && s->mixed) {
        uint32_t i = c->cand_count - 1;
        s->mixed->quality[i] = quality;
        s->mixed->source[i] = quality == MIX_RAW ? MIX_LITERAL :
                              quality == MIX_LEARNED ? MIX_USER : MIX_PINYIN;
    }
}

/*
 * Learned words and phrases that start the remaining input and end where a
 * syllable of the graph starts (or at the end of the input), highest user
 * score first within each length. Returns their number; ends[i] is the
 * input position each covers.
 */
static uint32_t learned_words(prime_context_t *c, uint32_t first, uint32_t *ends)
{
    ph_state_t *s = S(c);
    prime_user_hit_t hit[PRIME_USER_MAX_HITS];
    uint32_t nh = prime_ctx_user_prefixes(c, s->input + first, s->len - first, hit,
                                          PRIME_USER_MAX_HITS);
    uint32_t n = 0;
    for (uint32_t i = 0; i < nh; i++) {
        uint32_t end = skip_delims(s, first + hit[i].key_len);
        if (end < s->len && !s->ntok[end])
            continue;
        if (s->mixed && (first || hit[i].key_len != s->len) &&
            prime_mixed_table_hit(&c->method->table_file->dict, s->input + first,
                                  hit[i].key_len, hit[i].text, hit[i].text_len))
            continue;
        memcpy(s->learned[n], hit[i].text, hit[i].text_len);
        s->learned_len[n] = (uint8_t)hit[i].text_len;
        ends[n++] = end;
    }
    return n;
}

static void build_candidates(prime_context_t *c)
{
    ph_state_t *s = S(c);
    uint32_t ends[PRIME_USER_MAX_HITS];

    prime_ctx_clear_candidates(c);
    if (s->consumed >= s->len)
        return;
    memset(s->seen, 0, PRIME_MAX_CANDIDATES * 2 * sizeof(*s->seen));
    /* Learned phrases for all the input come before the sentence; learned
     * words lead the words of the same length. */
    uint32_t nl = learned_words(c, skip_delims(s, s->consumed), ends);
    for (uint32_t i = 0; i < nl; i++) {
        if (ends[i] == s->len)
            add_unique(c, s->learned[i], s->learned_len[i], 0, s->len, MIX_LEARNED);
    }
    if (s->sentence.len)
        add_unique(c, s->sentence.data, (uint32_t)s->sentence.len, s->dp[s->len], s->len,
                   s->sentence_quality);
    for (uint32_t i = 0; i < nl; i++) {
        if (ends[i] < s->len)
            pool_add(s, s->learned[i], s->learned_len[i], i, ends[i], MIX_LEARNED);
    }
    qsort(s->pool, s->npool, sizeof(*s->pool), cand_cmp);
    for (uint32_t i = 0; i < s->npool && c->cand_count < PRIME_MAX_CANDIDATES; i++)
        add_unique(c, s->pool[i].text, s->pool[i].text_len, s->pool[i].cost,
                   s->pool[i].end, s->pool[i].quality);
}

/* --------------------------------------------------------- preedit */

static void update_preedit(prime_context_t *c)
{
    ph_state_t *s = S(c);
    prime_buf_t *p = &s->preedit;
    uint32_t sel = (uint32_t)s->selected.len;

    p->len = 0;
    if (!prime_buf_append(c->engine, p, s->selected.data, s->selected.len))
        goto nomem;
    for (uint32_t i = s->consumed; i < s->len; i++) {
        bool boundary = i > s->consumed && i < 64 && (s->path_bounds >> i & 1) &&
                        s->input[i] != PH_DELIMITER && s->input[i - 1] != PH_DELIMITER;
        if (boundary && !prime_buf_append(c->engine, p, " ", 1))
            goto nomem;
        char shown[PRIME_DISPLAY_MAX];
        size_t n = prime_display_map(&c->method->display, s->typed + i, 1, shown, sizeof(shown));
        if (!prime_buf_append(c->engine, p, shown, n))
            goto nomem;
    }
    prime_ctx_set_preedit(c, p->data, p->len);
    c->seg_count = 0;
    if (sel) {
        c->seg[c->seg_count].start = 0;
        c->seg[c->seg_count].length = sel;
        c->seg[c->seg_count].status = PRIME_SEGMENT_CONVERTED;
        c->seg_count++;
    }
    if (p->len > sel) {
        c->seg[c->seg_count].start = sel;
        c->seg[c->seg_count].length = (uint32_t)p->len - sel;
        c->seg[c->seg_count].status = PRIME_SEGMENT_INPUT;
        c->seg_count++;
    }
    return;
nomem:
    c->oom = true;
}

static void update(prime_context_t *c)
{
    ph_state_t *s = S(c);
    if (s->consumed < s->len) {
        build_graph(opts(c), s);
        build_lattice(c);
        if (c->oom)
            return;
    } else {
        s->sentence.len = 0;
        s->npool = 0;
        s->path_bounds = 0;
    }
    build_candidates(c);
    /* A selected phonetic prefix locks the rest to the same decoder until
     * undone. Never reinterpret a syllable boundary as a table character. */
    if (!c->oom && s->mixed && s->len) {
        const mixed_opts_t *o = &opts(c)->mixed;
        if (!s->consumed) {
            const ph_edge_t *word = &s->edge[0][s->len];
            bool direct = c->cand_count && word->cost != PH_INF && word->quality != MIX_RAW &&
                          word->text_len == c->cands[0].text_len &&
                          !memcmp(word->text, c->cands[0].text, word->text_len);
            if (prime_mixed_merge(c, s->mixed, o, s->input, s->len, s->seen, direct))
                s->path_bounds = 0; /* Show a leading table code verbatim. */
        }
        prime_mixed_annotate(c, s->mixed, o);
    }
    if (!c->oom)
        update_preedit(c);
}

/* ------------------------------------------------------------ state */

static void ph_context_fini(prime_context_t *c)
{
    ph_state_t *s = S(c);
    if (!s)
        return;
    prime_engine_t *e = c->engine;
    prime_buf_free(e, &s->selected);
    prime_buf_free(e, &s->sentence);
    prime_buf_free(e, &s->preedit);
    prime_free(e, s->pool);
    prime_free(e, s->seen);
    prime_free(e, s->mixed);
    prime_free(e, s);
    c->estate = NULL;
}

static ph_state_t *state(prime_context_t *c)
{
    if (c->estate)
        return c->estate;
    ph_state_t *s = prime_alloc(c->engine, sizeof(*s));
    if (!s)
        return NULL;
    memset(s, 0, sizeof(*s));
    c->estate = s;
    s->pool = prime_alloc(c->engine, PH_POOL_MAX * sizeof(*s->pool));
    s->seen = prime_alloc(c->engine, PRIME_MAX_CANDIDATES * 2 * sizeof(*s->seen));
    if (c->method->table_file)
        s->mixed = prime_alloc(c->engine, sizeof(*s->mixed));
    if (!s->pool || !s->seen || (c->method->table_file && !s->mixed)) {
        ph_context_fini(c);
        return NULL;
    }
    if (s->mixed) {
        ph_opts_t *o = c->method->data;
        prime_mixed_prepare(c->method, &o->mixed);
    }
    return s;
}

static void ph_reset(prime_context_t *c)
{
    ph_state_t *s = S(c);
    if (!s)
        return;
    s->len = 0;
    s->consumed = 0;
    s->nundo = 0;
    s->selected.len = 0;
    s->sentence.len = 0;
    s->npool = 0;
    s->input[0] = '\0';
}

static bool composing(prime_context_t *c)
{
    ph_state_t *s = S(c);
    return s && s->len > 0;
}

static uint32_t clear(prime_context_t *c)
{
    ph_reset(c);
    prime_ctx_clear(c);
    return PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
}

/* Reserve the complete result before changing the input state. Allow room
 * for the punctuation key that can finish a composition in the same call. */
static uint32_t finish(prime_context_t *c, const char *tail, size_t len)
{
    ph_state_t *s = S(c);
    if (!prime_buf_reserve(c->engine, &c->commit,
                           c->commit.len + s->selected.len + len + PRIME_PUNCT_OUT_MAX + 1))
        return PRIME_RESULT_CONSUMED | PRIME_RESULT_NOMEM;
    prime_ctx_commit_append(c, s->selected.data, s->selected.len);
    prime_ctx_commit_append(c, tail, len);
    return clear(c);
}

static uint32_t ph_commit(prime_context_t *c)
{
    ph_state_t *s = S(c);
    if (!composing(c))
        return 0;
    /* The rest of the input as shown: Zhuyin symbols, not their keys. */
    char shown[PH_MAX_INPUT * PRIME_DISPLAY_MAX];
    return finish(c, shown,
                  prime_display_map(&c->method->display, s->typed + s->consumed,
                                    s->len - s->consumed, shown, sizeof(shown)));
}

/* Learn text1 + text2 for the input [from, end), without the delimiters
 * at either end. */
static void learn_input(prime_context_t *c, uint32_t from, uint32_t end, const char *text1,
                        size_t len1, const char *text2, size_t len2)
{
    ph_state_t *s = S(c);
    uint32_t a = skip_delims(s, from), b = end;
    while (b > a && s->input[b - 1] == PH_DELIMITER)
        b--;
    if (b > a)
        prime_ctx_learn(c, s->input + a, b - a, text1, len1, text2, len2);
}

/* Convert the input covered by candidate index; commit when all is done. */
static uint32_t ph_select(prime_context_t *c, uint32_t index)
{
    ph_state_t *s = S(c);
    if (!s || index >= c->cand_count)
        return 0;
    const prime_cand_t *k = &c->cands[index];
    uint32_t end = k->node;
    if (end <= s->consumed || end > s->len || s->nundo >= PH_MAX_INPUT)
        return 0;
    /* Count confirmations too. A mixed default must not create a Smart
     * preference vote. Only reinforce an already learned first choice. */
    bool learn = k->text != s->sentence.data || s->sentence_quality != MIX_RAW;
    if (s->mixed) {
        uint8_t source = s->mixed->source[index];
        learn = source == MIX_USER || (index && source != MIX_PREDICT && source != MIX_LITERAL);
    }
    if (learn)
        learn_input(c, s->consumed, end, k->text, k->text_len, NULL, 0);
    if (end == s->len && s->nundo > 0)
        learn_input(c, 0, end, s->selected.data, s->selected.len, k->text, k->text_len);
    if (end == s->len)
        return finish(c, k->text, k->text_len);

    /* A partial selection redraws the selected prefix and decodes a new
     * suffix. Reserve its text buffers while the old candidates are valid. */
    size_t remaining = s->len - end;
    size_t preedit_size = s->selected.len + k->text_len + (PRIME_DISPLAY_MAX + 1) * remaining + 1;
    if (!prime_buf_reserve(c->engine, &s->preedit, preedit_size) ||
        !prime_buf_reserve(c->engine, &c->preedit, preedit_size) ||
        !prime_buf_reserve(c->engine, &s->selected, s->selected.len + k->text_len + 1) ||
        !prime_buf_reserve(c->engine, &s->sentence, remaining * PRIME_DICT_MAX_TEXT_LEN + 1))
        return PRIME_RESULT_CONSUMED | PRIME_RESULT_NOMEM;

    s->undo[s->nundo].consumed = (uint8_t)s->consumed;
    s->undo[s->nundo].text_len = (uint32_t)s->selected.len;
    prime_buf_append(c->engine, &s->selected, k->text, k->text_len);
    s->nundo++;
    s->consumed = end;
    update(c);
    return PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
}

/* Commit the highlighted candidate, then the best sentence for the rest. */
static uint32_t commit_current(prime_context_t *c)
{
    if (!c->cand_count)
        return ph_commit(c);
    ph_state_t *s = S(c);
    const prime_cand_t *k = &c->cands[c->highlight];
    if (k->node < s->len) {
        size_t max_tail = (s->len - k->node) * PRIME_DICT_MAX_TEXT_LEN;
        if (!prime_buf_reserve(c->engine, &c->commit,
                               c->commit.len + s->selected.len + k->text_len + max_tail +
                                   PRIME_PUNCT_OUT_MAX + 1))
            return PRIME_RESULT_CONSUMED | PRIME_RESULT_NOMEM;
    }
    uint32_t r = ph_select(c, c->highlight);
    if (c->oom || (r & PRIME_RESULT_NOMEM) || !composing(c))
        return r;
    return c->cand_count ? ph_select(c, 0) : ph_commit(c);
}

/* Delimiters are stored as ' in input, as typed in typed. */
static bool append(ph_state_t *s, char ch, bool delimiter)
{
    if (s->len >= PH_MAX_INPUT)
        return false;
    s->typed[s->len] = ch;
    s->input[s->len++] = delimiter ? PH_DELIMITER : ch;
    s->input[s->len] = '\0';
    return true;
}

static bool is_code_char(const prime_context_t *c, uint32_t ch)
{
    const dp_map_t *map = opts(c)->pairs;
    if (map) {
        if (ch >= 'a' && ch <= 'z')
            return true;
        /* A non-letter final is punctuation except after a compatible
         * unpaired initial in the current run. */
        const ph_state_t *s = c->estate;
        if (!ch || ch >= 128 || !s || s->len == PH_MAX_INPUT)
            return false;
        uint32_t start = s->len;
        while (start > s->consumed && s->input[start - 1] != PH_DELIMITER)
            start--;
        return ((s->len - start) & 1) && dp_lookup(map, s->input[s->len - 1], (char)ch);
    }
    return ch && ch < 128 && ch != PH_DELIMITER &&
           (opts(c)->code_char[ch] || (c->method->table_file &&
                                       prime_dict_label(&c->method->table_file->dict, ch)));
}

static bool is_delimiter(const prime_context_t *c, uint32_t ch)
{
    return ch && ch < 128 && opts(c)->delimiter[ch];
}

/* A character that is not part of the input: punctuation or plain text. */
static uint32_t type_other_char(prime_context_t *c, uint32_t ch)
{
    const char *punct;
    size_t plen;
    bool was_composing = composing(c);

    if (was_composing) {
        uint32_t result = commit_current(c);
        if (result & PRIME_RESULT_NOMEM)
            return result;
    }
    if (!prime_ctx_punct(c, ch, &punct, &plen)) {
        if (!was_composing)
            return 0; /* typed by the application */
        char u[4];
        size_t n = prime_utf8_encode(ch, u);
        prime_ctx_commit_append(c, u, n);
        return PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
    }
    prime_ctx_commit_append(c, punct, plen);
    return PRIME_RESULT_CONSUMED | (was_composing ? PRIME_RESULT_UPDATE : 0);
}

static uint32_t backspace(prime_context_t *c)
{
    ph_state_t *s = S(c);
    if (s->len > s->consumed) {
        s->input[--s->len] = '\0';
    } else if (s->nundo) {
        s->nundo--;
        s->consumed = s->undo[s->nundo].consumed;
        s->selected.len = s->undo[s->nundo].text_len;
    }
    if (s->len == 0)
        return clear(c);
    update(c);
    return PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
}

/* A fifth letter can start another Wubi code. First try the extended
 * spelling. Protect normal/corrected Pinyin, unfinished syllables, single
 * dictionary words (even abbreviated prefixes) and learned phrases.
 * Only table-backed text survives rebuilding the candidates. */
static void extend_code(prime_context_t *c, char ch)
{
    ph_state_t *s = S(c);
    const mixed_opts_t *o = &opts(c)->mixed;
    const char *text = NULL;
    uint32_t len = 0, index = c->highlight;
    bool learned = false;
    if (s->mixed && o->smart_overflow && !s->consumed && s->len == 4 &&
        o->max_length == 4 && s->graph_type >= PH_ABBREV && index < c->cand_count &&
        prime_dict_label(&c->method->table_file->dict, (unsigned char)ch)) {
        const prime_cand_t *k = &c->cands[index];
        len = k->text_len;
        if (s->mixed->source[index] == MIX_EXACT)
            text = k->text;
        else if (s->mixed->source[index] == MIX_USER && k->node == s->len) {
            learned = true;
            text = prime_mixed_table_hit(&c->method->table_file->dict, s->input, s->len,
                                         k->text, len);
        }
    }
    if (!append(s, ch, false))
        return;
    update(c);
    if (!text || c->oom || s->graph_type < PH_ABBREV || s->word_prefix ||
        (c->cand_count && s->mixed->source[0] == MIX_USER))
        return;
    if (!prime_ctx_commit_append(c, text, len))
        return;
    if (index || learned)
        learn_input(c, 0, 4, text, len, NULL, 0);
    ph_reset(c);
    append(s, ch, false);
    update(c);
}

static uint32_t ph_process_key(prime_context_t *c, const prime_key_event_t *ev, uint32_t ch)
{
    const ph_opts_t *o = opts(c);
    const uint32_t done = PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
    uint32_t act = ev->action;

    if (!composing(c)) {
        if (is_code_char(c, ch)) {
            ph_state_t *s = state(c);
            if (!s)
                return PRIME_RESULT_NOMEM;
            append(s, (char)ch, false);
            update(c);
            return done;
        }
        return ch ? type_other_char(c, ch) : 0;
    }

    /* Keys of the input alphabet type even when bound to an action (the
     * Zhuyin digits 1 2 5 8 9 0); Shift+digit still selects. */
    ph_state_t *s = S(c);
    if (is_code_char(c, ch)) {
        extend_code(c, (char)ch);
        return done;
    }
    bool after_syllable = s->len > s->consumed && s->input[s->len - 1] != PH_DELIMITER;
    if (is_delimiter(c, ch) || (o->space_delimiter && ch == ' ' && after_syllable)) {
        /* A separator (or tone) after a syllable; repeated ones are ignored. */
        if (after_syllable && append(s, ch == ' ' ? PH_DELIMITER : (char)ch, true))
            update(c);
        return done;
    }
    if (o->shifted_select && ch && ch < 128 && !act) {
        /* Firmware may report the shifted symbol without the Shift bit. */
        static const char keys[] = "!@#$%^&*(";
        const char *pos = strchr(keys, (int)ch);
        if (pos)
            act = PRIME_ACTION_SELECT_1 + (uint32_t)(pos - keys);
    }
    switch (act) {
    case PRIME_ACTION_CONVERT:
        if (c->cand_count)
            return ph_select(c, c->highlight) | PRIME_RESULT_CONSUMED;
        return ph_commit(c);
    case PRIME_ACTION_COMMIT:
        return ph_commit(c);
    case PRIME_ACTION_CANCEL:
        return clear(c);
    case PRIME_ACTION_BACKSPACE:
        return backspace(c);
    case PRIME_ACTION_CANDIDATE_PREV:
    case PRIME_ACTION_SEGMENT_PREV:
        prime_ctx_set_highlight(c, (int64_t)c->highlight - 1);
        return done;
    case PRIME_ACTION_CANDIDATE_NEXT:
    case PRIME_ACTION_SEGMENT_NEXT:
        prime_ctx_set_highlight(c, (int64_t)c->highlight + 1);
        return done;
    case PRIME_ACTION_PAGE_PREV:
        prime_ctx_page(c, -1);
        return done;
    case PRIME_ACTION_PAGE_NEXT:
        prime_ctx_page(c, 1);
        return done;
    case PRIME_ACTION_SELECT_1:
    case PRIME_ACTION_SELECT_2:
    case PRIME_ACTION_SELECT_3:
    case PRIME_ACTION_SELECT_4:
    case PRIME_ACTION_SELECT_5:
    case PRIME_ACTION_SELECT_6:
    case PRIME_ACTION_SELECT_7:
    case PRIME_ACTION_SELECT_8:
    case PRIME_ACTION_SELECT_9: {
        uint32_t n = act - PRIME_ACTION_SELECT_1;
        uint32_t index = prime_ctx_page_digit(c, n);
        if (index < c->cand_count)
            return ph_select(c, index) | PRIME_RESULT_CONSUMED;
        return PRIME_RESULT_CONSUMED;
    }
    default:
        break;
    }

    if (ch && ch < 0x80 && strchr(o->page_prev_keys, (int)ch)) {
        prime_ctx_page(c, -1);
        return done;
    }
    if (ch && ch < 0x80 && strchr(o->page_next_keys, (int)ch)) {
        prime_ctx_page(c, 1);
        return done;
    }
    if (ch)
        return type_other_char(c, ch);
    return PRIME_RESULT_CONSUMED; /* other keys do nothing while composing */
}

/* ------------------------------------------------- failed calls (§6) */

/*
 * A call that runs out of memory leaves the context as it was (plan.md §6).
 * The preedit and candidates follow from the input and the converted
 * prefix, and every buffer only grows, so restoring them and recomputing
 * always fits. The selected text is only appended to or cut, so restoring
 * its length restores it. The context drops the commit text the call added.
 */
typedef struct ph_saved {
    char input[PH_MAX_INPUT + 1];
    char typed[PH_MAX_INPUT + 1];
    uint32_t len, consumed, nundo;
    size_t selected_len;
    uint32_t highlight;
    uint32_t punct_alt[sizeof(((prime_context_t *)0)->punct_alt) / sizeof(uint32_t)];
} ph_saved_t;

static void ph_save(prime_context_t *c, ph_saved_t *v)
{
    const ph_state_t *s = S(c);
    memset(v, 0, sizeof(*v));
    if (s) {
        memcpy(v->input, s->input, sizeof(v->input));
        memcpy(v->typed, s->typed, sizeof(v->typed));
        v->len = s->len;
        v->consumed = s->consumed;
        v->nundo = s->nundo;
        v->selected_len = s->selected.len;
    }
    v->highlight = c->highlight;
    memcpy(v->punct_alt, c->punct_alt, sizeof(v->punct_alt));
}

/* The undo entries below nundo never change within a call. */
static uint32_t ph_checked(prime_context_t *c, const ph_saved_t *v, uint32_t r)
{
    ph_state_t *s = S(c);
    if (!c->oom && !(r & PRIME_RESULT_NOMEM))
        return r;
    c->oom = false;
    memcpy(c->punct_alt, v->punct_alt, sizeof(v->punct_alt));
    if (s) {
        memcpy(s->input, v->input, sizeof(v->input));
        memcpy(s->typed, v->typed, sizeof(v->typed));
        s->len = v->len;
        s->consumed = v->consumed;
        s->nundo = v->nundo;
        s->selected.len = v->selected_len;
        if (s->len)
            update(c);
        else
            prime_ctx_clear(c);
    }
    c->highlight = v->highlight;
    c->oom = false;
    return PRIME_RESULT_NOMEM;
}

static uint32_t ph_process_key_checked(prime_context_t *c, const prime_key_event_t *ev,
                                       uint32_t ch)
{
    ph_saved_t v;
    ph_save(c, &v);
    return ph_checked(c, &v, ph_process_key(c, ev, ch));
}

static uint32_t ph_select_checked(prime_context_t *c, uint32_t index)
{
    ph_saved_t v;
    ph_save(c, &v);
    return ph_checked(c, &v, ph_select(c, index));
}

static uint32_t ph_commit_checked(prime_context_t *c)
{
    ph_saved_t v;
    ph_save(c, &v);
    return ph_checked(c, &v, ph_commit(c));
}

const prime_engine_class_t prime_phonetic_engine_class = {
    .name = "phonetic",
    .needs_dict = true,
    .method_init = ph_method_init,
    .method_option = ph_method_option,
    .method_configure = ph_method_configure,
    .method_fini = ph_method_fini,
    .context_fini = ph_context_fini,
    .reset = ph_reset,
    .process_key = ph_process_key_checked,
    .select = ph_select_checked,
    .commit = ph_commit_checked,
    .resize_segment = NULL,
};

/* Both classes use one composition, selection, rollback and commit path. */
const prime_engine_class_t prime_mixed_engine_class = {
    .name = "mixed",
    .needs_dict = true,
    .method_init = ph_method_init,
    .method_option = ph_method_option,
    .method_fini = ph_method_fini,
    .context_fini = ph_context_fini,
    .reset = ph_reset,
    .process_key = ph_process_key_checked,
    .select = ph_select_checked,
    .commit = ph_commit_checked,
};
