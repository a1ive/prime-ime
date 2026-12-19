/* SPDX-License-Identifier: MPL-2.0 */
/* Wubi and Pinyin share one composition. Merge stable runs of candidates,
 * never compare unigram costs from independently normalized dictionaries. */
#include <string.h>

#include "mixed.h"

bool prime_mixed_option(mixed_opts_t *o, prime_span_t key, prime_span_t value)
{
    if (prime_span_eq(key, "priority")) {
        if (prime_span_eq(value, "smart"))
            o->priority = MIX_SMART;
        else if (prime_span_eq(value, "wubi_first"))
            o->priority = MIX_WUBI_FIRST;
        else if (prime_span_eq(value, "pinyin_first"))
            o->priority = MIX_PINYIN_FIRST;
        else
            return false;
        return true;
    }
    if (prime_span_eq(key, "show_source"))
        return prime_span_bool(value, &o->show_source);
    if (prime_span_eq(key, "table_completion"))
        return prime_span_bool(value, &o->completion);
    uint32_t n;
    if (prime_span_eq(key, "table_completion_limit") &&
        prime_span_uint(value, &n) && n <= PRIME_MAX_CANDIDATES) {
        o->limit = n;
        return true;
    }
    if (prime_span_eq(key, "table_max_length") && prime_span_uint(value, &n) &&
        n && n <= PRIME_DICT_MAX_KEY_LEN) {
        o->max_length = n;
        return true;
    }
    return false;
}

enum { LEARNED, FULL, WEAK, PARTIAL, RAW, EXACT, PREDICT, GROUP_COUNT };

typedef struct {
    prime_context_t *c;
    mixed_state_t *s;
    const mixed_opts_t *opts;
    uint32_t *seen;
    uint32_t len, np, nt;
    uint32_t next[GROUP_COUNT];
    bool table_first;
} merge_t;

static unsigned group(const merge_t *m, uint32_t i)
{
    uint8_t q = m->s->quality[i];
    if (q == MIX_RAW)
        return RAW;
    if (m->s->phonetic[i].node < m->len)
        return PARTIAL;
    if (q == MIX_LEARNED)
        return LEARNED;
    return q == MIX_FULL ? FULL : WEAK;
}

/* Each group keeps its place when the first page quota is reached.
 * A table pick always consumes the whole code, including a completion. */
static void emit(merge_t *m, unsigned which, uint32_t until)
{
    prime_context_t *c = m->c;
    bool table = which == EXACT || which == PREDICT;
    uint32_t count = table ? m->nt : m->np;
    while (m->next[which] < count && c->cand_count < until && !c->oom) {
        uint32_t i = m->next[which]++;
        const prime_cand_t *k = table ? &m->s->table[i] : &m->s->phonetic[i];
        if (table ? ((k->node == PRIME_DICT_NODE_NONE) != (which == EXACT))
                  : group(m, i) != which)
            continue;
        uint32_t index = c->cand_count;
        if (!prime_ctx_add_unique(c, m->seen, true, k->text, k->text_len, k->cost,
                                  table ? m->len : k->node))
            continue;
        if (!index)
            m->table_first = table;
        m->s->completion[index] = which == PREDICT;
        if (which == PREDICT)
            prime_table_hint(c, &c->method->table_file->dict, index, k->node, m->len);
        else if (m->opts->show_source) {
            const char *label = table ? "五" : which == LEARNED ? "习" : "拼";
            prime_ctx_set_comment(c, index, label, strlen(label));
        }
    }
}

/* A learned table code is only a preference for the complete code.
 * It must not become a Pinyin prefix for a longer composition. */
bool prime_mixed_table_hit(const prime_dict_t *d, const char *input, uint32_t len,
                           const char *text, uint32_t text_len)
{
    uint32_t key, first;
    if (len > d->max_key_len || !prime_dict_lookup(d, input, len, &key))
        return false;
    uint32_t count = prime_dict_key_entries(d, key, &first);
    for (uint32_t i = 0; i < count; i++) {
        prime_dict_entry_view_t e;
        if (!prime_dict_entry(d, first + i, &e))
            break;
        if (e.text_len == text_len && !memcmp(e.text, text, text_len))
            return true;
    }
    return false;
}

bool prime_mixed_merge(prime_context_t *c, mixed_state_t *s, const mixed_opts_t *o,
                       const char *input, uint32_t len, uint32_t *seen)
{
    const prime_dict_t *table = &c->method->table_file->dict;
    memset(s->completion, 0, c->cand_count * sizeof(*s->completion));
    if (len > o->max_length || len > table->max_key_len || memchr(input, '\'', len))
        return false;
    merge_t m = { .c = c, .s = s, .opts = o, .seen = seen, .len = len, .np = c->cand_count };
    if (m.np)
        memcpy(s->phonetic, c->cands, m.np * sizeof(*c->cands));
    prime_ctx_clear_candidates(c);
    prime_table_query(c, table, input, len, true, o->completion ? o->limit : 0);
    if (c->oom)
        return false;
    m.nt = c->cand_count;
    if (!m.nt) {
        if (m.np)
            memcpy(c->cands, s->phonetic, m.np * sizeof(*c->cands));
        c->cand_count = m.np;
        return false;
    }
    memcpy(s->table, c->cands, m.nt * sizeof(*c->cands));
    prime_ctx_clear_candidates(c);
    memset(seen, 0, 2 * PRIME_MAX_CANDIDATES * sizeof(*seen));

    /* Smart gives single-letter codes to Wubi. A complete spelling wins
     * from two letters on. An abbreviation or correction never beats an
     * exact table code. Leave space on page one for the other source. */
    uint32_t page = c->method->page_size;
    uint32_t lead = page > 1 ? page - 1 : 1;
    if (lead > 3)
        lead = 3;
    bool prefer_full = o->priority == MIX_PINYIN_FIRST ||
                       (o->priority == MIX_SMART && len > 1);
    emit(&m, LEARNED, PRIME_MAX_CANDIDATES);
    if (prefer_full)
        emit(&m, FULL, 1);
    bool full_leads = c->cand_count != 0;
    emit(&m, EXACT, lead);
    uint32_t first_phonetic = c->cand_count;
    emit(&m, FULL, lead);
    emit(&m, WEAK, lead);
    if (!full_leads && c->cand_count == first_phonetic) {
        /* Wubi filled the leading slots. Give the next one to Pinyin. */
        uint32_t next = c->cand_count + 1;
        emit(&m, FULL, next);
        emit(&m, WEAK, next);
    }
    /* Reserve two shortcuts when a long run of abbreviations would
     * otherwise hide every completion. Exact matches keep precedence. */
    if (!full_leads && (m.next[EXACT] == m.nt ||
                        s->table[m.next[EXACT]].node != PRIME_DICT_NODE_NONE))
        emit(&m, PREDICT, page);
    emit(&m, EXACT, PRIME_MAX_CANDIDATES);
    emit(&m, FULL, PRIME_MAX_CANDIDATES);
    emit(&m, WEAK, PRIME_MAX_CANDIDATES);
    emit(&m, PREDICT, PRIME_MAX_CANDIDATES);
    emit(&m, PARTIAL, PRIME_MAX_CANDIDATES);
    emit(&m, RAW, PRIME_MAX_CANDIDATES);
    /* Learned exact table picks lead as learned words on later queries. */
    if (m.np && c->cand_count && group(&m, 0) == LEARNED) {
        const prime_cand_t *k = &c->cands[0];
        return prime_mixed_table_hit(table, input, len, k->text, k->text_len);
    }
    return m.table_first;
}
