/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Table engine (plan.md §3.1): shape-based input methods such as Wubi,
 * Cangjie and Quick. The dictionary maps codes to texts; the engine does
 * code lookup, prefix completion, ranking by cost, paging and selection.
 *
 * Method options ([table] section):
 *
 *   max_code_length    = 4      ; default: the longest code in the dictionary
 *   auto_commit_unique = true   ; commit a full-length code with one candidate
 *   commit_on_overflow = true   ; a code character past max_code_length
 *                               ; commits the highlighted candidate first
 *   completion         = true   ; also list longer codes starting with the input
 *   completion_limit   = 30
 *   code_chars         = abc... ; default: the dictionary's code alphabet
 *   extended_charset   = true   ; false hides texts with CJK Extension A-J or
 *                               ; compatibility ideographs (librime's
 *                               ; charset_filter, Unifont lacks most of them)
 *   page_prev_keys     = -      ; characters that page while composing
 *   page_next_keys     = =
 *
 * Keys while composing: code characters extend the code; convert (Space)
 * commits the highlighted candidate; select_1..9 commit from the current
 * page; commit (Enter) commits the raw code; cancel (Esc) discards; any
 * other character commits the highlighted candidate and is then typed
 * itself (or its [punct] mapping).
 */
#include <string.h>

#include "prime_internal.h"
#include "prime_utf8.h"

typedef struct table_opts {
    uint32_t max_code_length;
    uint32_t completion_limit;
    bool auto_commit_unique;
    bool commit_on_overflow;
    bool completion;
    bool extended_charset;
    bool has_code_chars;
    char code_chars[64];
    char page_prev_keys[8];
    char page_next_keys[8];
} table_opts_t;

#define T(c) (&(c)->u.table)

static const table_opts_t *opts(const prime_context_t *c)
{
    return c->method->data;
}

/* --------------------------------------------------------- options */

static prime_status_t table_method_init(prime_method_t *m)
{
    table_opts_t *o = prime_alloc(m->engine, sizeof(*o));
    if (!o)
        return PRIME_E_NOMEM;
    memset(o, 0, sizeof(*o));
    o->max_code_length = m->dict.max_key_len;
    o->completion_limit = 30;
    o->commit_on_overflow = true;
    o->completion = true;
    o->extended_charset = true;
    m->data = o;
    return PRIME_OK;
}

static void table_method_fini(prime_method_t *m)
{
    prime_free(m->engine, m->data);
    m->data = NULL;
}

static bool table_method_option(prime_method_t *m, prime_span_t key, prime_span_t value)
{
    table_opts_t *o = m->data;
    uint32_t n;

    if (prime_span_eq(key, "max_code_length")) {
        if (!prime_span_uint(value, &n) || n < 1 || n > PRIME_DICT_MAX_KEY_LEN)
            return false;
        o->max_code_length = n;
    } else if (prime_span_eq(key, "completion_limit")) {
        if (!prime_span_uint(value, &n) || n > PRIME_MAX_CANDIDATES)
            return false;
        o->completion_limit = n;
    } else if (prime_span_eq(key, "auto_commit_unique")) {
        return prime_span_bool(value, &o->auto_commit_unique);
    } else if (prime_span_eq(key, "commit_on_overflow")) {
        return prime_span_bool(value, &o->commit_on_overflow);
    } else if (prime_span_eq(key, "completion")) {
        return prime_span_bool(value, &o->completion);
    } else if (prime_span_eq(key, "extended_charset")) {
        return prime_span_bool(value, &o->extended_charset);
    } else if (prime_span_eq(key, "code_chars")) {
        if (value.len >= sizeof(o->code_chars))
            return false;
        prime_span_copy(value, o->code_chars, sizeof(o->code_chars));
        o->has_code_chars = true;
    } else if (prime_span_eq(key, "page_prev_keys")) {
        if (value.len >= sizeof(o->page_prev_keys))
            return false;
        prime_span_copy(value, o->page_prev_keys, sizeof(o->page_prev_keys));
    } else if (prime_span_eq(key, "page_next_keys")) {
        if (value.len >= sizeof(o->page_next_keys))
            return false;
        prime_span_copy(value, o->page_next_keys, sizeof(o->page_next_keys));
    } else {
        return false;
    }
    return true;
}

static bool in_utf8_set(const char *set, uint32_t ch)
{
    size_t len = strlen(set), pos = 0;
    while (pos < len) {
        uint32_t cp;
        pos += prime_utf8_decode(set + pos, len - pos, &cp);
        if (cp == ch)
            return true;
    }
    return false;
}

static bool is_code_char(const prime_context_t *c, uint32_t ch)
{
    const table_opts_t *o = opts(c);
    if (!ch)
        return false;
    if (o->has_code_chars)
        return in_utf8_set(o->code_chars, ch);
    return prime_dict_label(&c->method->dict, ch) != 0;
}

/* ------------------------------------------------------ candidates */

typedef struct {
    prime_context_t *c;
    const prime_dict_t *dict;
    bool extended;
    uint32_t first;       /* first completion candidate */
    uint32_t limit;
} complete_t;

static bool same_text(const prime_cand_t *k, const char *text, uint32_t len)
{
    return k->text_len == len && memcmp(k->text, text, len) == 0;
}

/* librime charset_filter: CJK Extension A-J and compatibility ideographs. */
bool prime_table_extended_cjk(uint32_t ch)
{
    return (ch >= 0x3400 && ch <= 0x4dbf) || (ch >= 0x20000 && ch <= 0x2a6df) ||
           (ch >= 0x2a700 && ch <= 0x2ee5f) || (ch >= 0x30000 && ch <= 0x3347f) ||
           (ch >= 0xf900 && ch <= 0xfaff) || (ch >= 0x2f800 && ch <= 0x2fa1f);
}

static bool in_charset(bool extended, const char *text, size_t len)
{
    if (extended)
        return true;
    for (size_t i = 0; i < len;) {
        uint32_t ch;
        i += prime_utf8_decode(text + i, len - i, &ch);
        if (prime_table_extended_cjk(ch))
            return false;
    }
    return true;
}

/* Insert a completion, keeping [first, count) sorted by cost and unique. */
static void add_completion(complete_t *cc, const char *text, uint32_t len, uint32_t cost,
                           uint32_t node)
{
    prime_context_t *c = cc->c;
    uint32_t n = c->cand_count;
    if (!in_charset(cc->extended, text, len))
        return;

    for (uint32_t i = 0; i < cc->first; i++) {
        if (same_text(&c->cands[i], text, len))
            return; /* already an exact match */
    }
    for (uint32_t i = cc->first; i < n; i++) {
        if (!same_text(&c->cands[i], text, len))
            continue;
        if (c->cands[i].cost <= cost)
            return;
        /* Cheaper duplicate: drop the old one. */
        memmove(&c->cands[i], &c->cands[i + 1], (n - i - 1) * sizeof(prime_cand_t));
        c->cand_count = --n;
        break;
    }
    if (n - cc->first >= cc->limit) {
        if (c->cands[n - 1].cost <= cost)
            return; /* list is full of better candidates */
        c->cand_count = --n;
    }
    /* Position after all candidates with cost <= this one (stable). */
    uint32_t pos = n;
    while (pos > cc->first && c->cands[pos - 1].cost > cost)
        pos--;
    if (!prime_ctx_add_candidate(c, text, len, cost, node))
        return;
    prime_cand_t k = c->cands[n];
    memmove(&c->cands[pos + 1], &c->cands[pos], (n - pos) * sizeof(prime_cand_t));
    c->cands[pos] = k;
}

static bool complete_cb(void *user, uint32_t key, uint32_t key_node, uint32_t depth)
{
    complete_t *cc = user;
    const prime_dict_t *d = cc->dict;
    uint32_t first, n;

    if (depth == 0)
        return true; /* the exact match */
    n = prime_dict_key_entries(d, key, &first);
    for (uint32_t i = 0; i < n; i++) {
        prime_dict_entry_view_t e;
        if (!prime_dict_entry(d, first + i, &e))
            break;
        /* Entries are sorted by cost: stop once they cannot get in. */
        uint32_t cnt = cc->c->cand_count - cc->first;
        if (cnt >= cc->limit && cc->c->cands[cc->c->cand_count - 1].cost <= e.cost)
            break;
        add_completion(cc, e.text, (uint32_t)e.text_len, e.cost, key_node);
    }
    return true;
}

/* Learned texts of the code first, in user score order. Only exact
 * matches move: learning reorders the table, it adds nothing to it. */
static void promote_learned(prime_context_t *c, uint32_t exact)
{
    prime_user_hit_t hit[PRIME_USER_MAX_HITS];
    uint32_t nh = prime_ctx_user_lookup(c, T(c)->input, T(c)->input_len, hit, PRIME_USER_MAX_HITS);
    for (uint32_t h = nh; h-- > 0;) {
        for (uint32_t i = 0; i < exact; i++) {
            if (same_text(&c->cands[i], hit[h].text, hit[h].text_len)) {
                prime_cand_t k = c->cands[i];
                memmove(&c->cands[1], &c->cands[0], i * sizeof(k));
                c->cands[0] = k;
                break;
            }
        }
    }
}

/* Both callers publish into an empty candidate list. Only the standalone
 * table engine promotes learned entries here. Mixed ranks them across sources. */
void prime_table_query(prime_context_t *c, const prime_dict_t *d, const char *input,
                       uint32_t len, bool extended, uint32_t limit)
{
    uint32_t node = prime_dict_walk(d, PRIME_DICT_ROOT, input, len);
    if (node == PRIME_DICT_NODE_NONE)
        return;
    uint32_t key;
    if (prime_dict_node_key(d, node, &key)) {
        uint32_t first, n = prime_dict_key_entries(d, key, &first);
        for (uint32_t i = 0; i < n; i++) {
            prime_dict_entry_view_t e;
            if (!prime_dict_entry(d, first + i, &e))
                break;
            if (in_charset(extended, e.text, e.text_len) &&
                !prime_ctx_add_candidate(c, e.text, (uint32_t)e.text_len, e.cost,
                                         PRIME_DICT_NODE_NONE))
                break;
        }
    }
    if (limit) {
        complete_t cc = { c, d, extended, c->cand_count, limit };
        prime_dict_predict(d, node, complete_cb, &cc);
    }
}

void prime_table_hint(prime_context_t *c, const prime_dict_t *d, uint32_t index,
                      uint32_t node, uint32_t len)
{
    char code[PRIME_DICT_MAX_KEY_LEN * 4 + 1];
    char shown[PRIME_DICT_MAX_KEY_LEN * PRIME_DISPLAY_MAX];
    size_t n = prime_dict_node_path(d, node, code, sizeof(code));
    if (n > len)
        prime_ctx_set_comment(c, index, shown,
                              prime_display_map(&c->method->display, code + len, n - len,
                                                shown, sizeof(shown)));
}

static void update(prime_context_t *c)
{
    const prime_dict_t *d = &c->method->dict;
    const table_opts_t *o = opts(c);
    char shown[PRIME_DICT_MAX_KEY_LEN * PRIME_DISPLAY_MAX];
    prime_ctx_clear_candidates(c);
    prime_ctx_set_preedit(c, shown,
                          prime_display_map(&c->method->display, T(c)->input, T(c)->input_len,
                                            shown, sizeof(shown)));
    if (!T(c)->input_len)
        return;
    prime_table_query(c, d, T(c)->input, T(c)->input_len, o->extended_charset,
                      o->completion ? o->completion_limit : 0);
    uint32_t exact = 0;
    while (exact < c->cand_count && c->cands[exact].node == PRIME_DICT_NODE_NONE)
        exact++;
    if (exact)
        promote_learned(c, exact);
    for (uint32_t i = exact; i < c->cand_count; i++)
        prime_table_hint(c, d, i, c->cands[i].node, T(c)->input_len);
}

/* ------------------------------------------------------------ input */

static void table_reset(prime_context_t *c)
{
    T(c)->input_len = 0;
    T(c)->input_syms = 0;
    T(c)->input[0] = '\0';
}

static uint32_t clear(prime_context_t *c)
{
    table_reset(c);
    prime_ctx_clear(c);
    return PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
}

static uint32_t commit_candidate(prime_context_t *c, uint32_t index)
{
    const prime_cand_t *k = &c->cands[index];
    /* Only ambiguous exact matches need ranking. Ignore completions and
     * unambiguous codes (including automatic commits). */
    if (k->node == PRIME_DICT_NODE_NONE && c->cand_count > 1 &&
        c->cands[1].node == PRIME_DICT_NODE_NONE)
        prime_ctx_learn(c, T(c)->input, T(c)->input_len, k->text, k->text_len, NULL, 0);
    prime_ctx_commit_append(c, k->text, k->text_len);
    return clear(c);
}

static uint32_t select_candidate(prime_context_t *c, uint32_t index)
{
    if (index >= c->cand_count)
        return 0;
    return commit_candidate(c, index);
}

static uint32_t commit_code(prime_context_t *c)
{
    if (!T(c)->input_len)
        return 0;
    if (!prime_ctx_commit_append(c, T(c)->input, T(c)->input_len))
        return PRIME_RESULT_CONSUMED | PRIME_RESULT_NOMEM;
    return clear(c);
}

/* Commit what the composition stands for: the highlighted candidate, or
 * the raw code when there is none. */
static void commit_current(prime_context_t *c)
{
    if (c->cand_count)
        commit_candidate(c, c->highlight);
    else
        commit_code(c);
}

static bool append(prime_context_t *c, uint32_t ch)
{
    char u[4];
    size_t n = prime_utf8_encode(ch, u);
    if (!n || T(c)->input_syms >= PRIME_DICT_MAX_KEY_LEN ||
        T(c)->input_len + n >= sizeof(T(c)->input))
        return false;
    memcpy(T(c)->input + T(c)->input_len, u, n);
    T(c)->input_len += (uint32_t)n;
    T(c)->input_syms++;
    T(c)->input[T(c)->input_len] = '\0';
    return true;
}

static uint32_t type_code_char(prime_context_t *c, uint32_t ch)
{
    const table_opts_t *o = opts(c);

    if (T(c)->input_syms >= o->max_code_length) {
        if (!o->commit_on_overflow)
            return PRIME_RESULT_CONSUMED; /* code is full: reject */
        /* Commit the highlighted candidate (an empty code is dropped). */
        if (c->cand_count)
            commit_candidate(c, c->highlight);
        else
            clear(c);
    }
    if (!append(c, ch))
        return PRIME_RESULT_CONSUMED;
    update(c);
    if (o->auto_commit_unique && T(c)->input_syms >= o->max_code_length && c->cand_count == 1)
        commit_candidate(c, 0);
    return PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
}

/* A character that is not part of a code: punctuation or plain text. */
static uint32_t type_other_char(prime_context_t *c, uint32_t ch)
{
    const char *punct;
    size_t plen;
    bool was_composing = T(c)->input_len > 0;

    if (!prime_ctx_punct(c, ch, &punct, &plen)) {
        if (!was_composing)
            return 0; /* typed by the application */
        commit_current(c);
        char u[4];
        size_t n = prime_utf8_encode(ch, u);
        prime_ctx_commit_append(c, u, n);
        return PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
    }
    if (was_composing)
        commit_current(c);
    prime_ctx_commit_append(c, punct, plen);
    return PRIME_RESULT_CONSUMED | (was_composing ? PRIME_RESULT_UPDATE : 0);
}

static uint32_t process_key(prime_context_t *c, const prime_key_event_t *ev, uint32_t ch)
{
    const table_opts_t *o = opts(c);
    uint32_t act = ev->action;

    if (!T(c)->input_len) {
        if (is_code_char(c, ch))
            return type_code_char(c, ch);
        return ch ? type_other_char(c, ch) : 0;
    }

    /* Composing: every key is consumed. */
    const uint32_t done = PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
    switch (act) {
    case PRIME_ACTION_CONVERT:
        if (c->cand_count)
            return commit_candidate(c, c->highlight);
        return clear(c); /* empty code */
    case PRIME_ACTION_COMMIT:
        return commit_code(c);
    case PRIME_ACTION_CANCEL:
        return clear(c);
    case PRIME_ACTION_BACKSPACE: {
        size_t l = prime_utf8_prev_len(T(c)->input, T(c)->input_len);
        T(c)->input_len -= (uint32_t)l;
        T(c)->input_syms--;
        T(c)->input[T(c)->input_len] = '\0';
        update(c);
        return done;
    }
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
            return commit_candidate(c, index);
        if (is_code_char(c, ch))
            break; /* digits as code characters */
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
    if (is_code_char(c, ch))
        return type_code_char(c, ch);
    if (ch)
        return type_other_char(c, ch);
    return PRIME_RESULT_CONSUMED; /* other keys do nothing while composing */
}

/* ------------------------------------------------- failed calls (§6) */

/*
 * A call that runs out of memory leaves the context as it was (plan.md §6).
 * The preedit and candidates follow from the code, and the context's
 * buffers only grow, so restoring the code and recomputing always fits.
 * The context drops the commit text the call added.
 */
typedef struct saved {
    unsigned char code[sizeof(((prime_context_t *)0)->u.table)];
    uint32_t highlight;
    uint32_t punct_alt[sizeof(((prime_context_t *)0)->punct_alt) / sizeof(uint32_t)];
} saved_t;

static void save(const prime_context_t *c, saved_t *s)
{
    memcpy(s->code, &c->u.table, sizeof(s->code));
    s->highlight = c->highlight;
    memcpy(s->punct_alt, c->punct_alt, sizeof(s->punct_alt));
}

static uint32_t checked(prime_context_t *c, const saved_t *s, uint32_t r)
{
    if (!c->oom && !(r & PRIME_RESULT_NOMEM))
        return r;
    memcpy(&c->u.table, s->code, sizeof(s->code));
    memcpy(c->punct_alt, s->punct_alt, sizeof(s->punct_alt));
    update(c);
    c->highlight = s->highlight;
    c->oom = false;
    return PRIME_RESULT_NOMEM;
}

static uint32_t table_process_key(prime_context_t *c, const prime_key_event_t *ev, uint32_t ch)
{
    saved_t s;
    save(c, &s);
    return checked(c, &s, process_key(c, ev, ch));
}

static uint32_t table_select(prime_context_t *c, uint32_t index)
{
    saved_t s;
    save(c, &s);
    return checked(c, &s, select_candidate(c, index));
}

static uint32_t table_commit(prime_context_t *c)
{
    saved_t s;
    save(c, &s);
    return checked(c, &s, commit_code(c));
}

const prime_engine_class_t prime_table_engine_class = {
    .name = "table",
    .needs_dict = true,
    .method_init = table_method_init,
    .method_option = table_method_option,
    .method_fini = table_method_fini,
    .reset = table_reset,
    .process_key = table_process_key,
    .select = table_select,
    .commit = table_commit,
    .resize_segment = NULL,
};
