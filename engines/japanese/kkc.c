/* SPDX-License-Identifier: MPL-2.0 */
/* Viterbi over all dictionary arcs. The sentence keeps the best predecessor
 * per arc; a focused interval retains K predecessors for local alternatives. */
#include <string.h>
#include "japanese.h"

typedef struct path {
    uint32_t entry, prev, sibling;
    int32_t cost;
    uint16_t begin, end, lid, rid;
} path_t;

typedef struct lattice {
    prime_context_t *ctx;
    jp_frame_t *f;
    unsigned begin, end, limit, cut;
    uint16_t left, right;
    uint32_t heads[JP_MAX_READING + 1];
    path_t *paths;
    size_t used, capacity;
} lattice_t;

typedef struct ranked {
    uint32_t index;
    int32_t cost;
} ranked_t;

static unsigned connection(const prime_dict_t *d, unsigned rid, unsigned lid)
{
    size_t index = (size_t)rid * d->pos_count + lid;
    if (d->connection_width == 2)
        return ((const uint16_t *)d->connections)[index];
    unsigned v = d->connections[index];
    return v == 255 ? PRIME_DICT_COST_INVALID : v * PRIME_DICT_COST_STEP;
}

/* Keep earlier paths on ties. */
static void insert(ranked_t *best, unsigned *count, unsigned limit, ranked_t item)
{
    unsigned pos = *count;
    if (pos == limit && item.cost >= best[pos - 1].cost)
        return;
    if (pos < limit)
        ++*count;
    while (pos && item.cost < best[pos - 1].cost) {
        if (pos < limit)
            best[pos] = best[pos - 1];
        --pos;
    }
    best[pos] = item;
}

static bool add_arc(lattice_t *l, unsigned begin, unsigned end, uint32_t entry,
                    prime_dict_pos_t pos, unsigned cost)
{
    const prime_dict_t *d = &l->ctx->method->dict;
    ranked_t best[JP_LOCAL_PATHS];
    unsigned n = 0;
    if (begin == l->begin) {
        if (!begin)
            cost += d->penalties[2u * pos.lid];
        best[n++] = (ranked_t){0, (int32_t)(cost + connection(d, l->left, pos.lid))};
    } else {
        for (uint32_t i = l->heads[begin]; i; i = l->paths[i].sibling) {
            const path_t *p = &l->paths[i];
            int32_t score = p->cost + (int32_t)(cost + connection(d, p->rid, pos.lid));
            insert(best, &n, l->limit, (ranked_t){i, score});
        }
    }
    if (l->used + n > l->capacity) {
        size_t cap = l->capacity ? 2 * l->capacity : 256;
        if (cap > SIZE_MAX / sizeof(path_t) || cap > UINT32_MAX)
            return false;
        path_t *p = prime_alloc(l->ctx->engine, cap * sizeof(*p));
        if (!p)
            return false;
        if (l->paths)
            memcpy(p, l->paths, l->used * sizeof(*p));
        prime_free(l->ctx->engine, l->paths);
        l->paths = p;
        l->capacity = cap;
    }
    while (n) {
        ranked_t r = best[--n];
        uint32_t i = (uint32_t)l->used++;
        l->paths[i] = (path_t){entry,           r.index,       l->heads[end], r.cost,
                               (uint16_t)begin, (uint16_t)end, pos.lid,       pos.rid};
        l->heads[end] = i;
    }
    return true;
}

static bool search(lattice_t *l, ranked_t *best, unsigned *count)
{
    const prime_dict_t *d = &l->ctx->method->dict;
    const jp_method_t *m = l->ctx->method->data;
    l->used = 1; /* predecessor zero is BOS */
    for (unsigned i = l->begin; i < l->end; ++i) {
        uint32_t node = PRIME_DICT_ROOT;
        unsigned stop = i < l->cut ? l->cut : l->end;
        for (unsigned j = i; j < stop && j - i < d->max_key_len; ++j) {
            node = prime_dict_step(d, node, l->f->reading[j]);
            if (node == PRIME_DICT_NODE_NONE)
                break;
            uint32_t key, first;
            if (!prime_dict_node_key(d, node, &key))
                continue;
            uint32_t n = prime_dict_key_entries(d, key, &first);
            for (uint32_t k = 0; k < n; ++k) {
                prime_dict_entry_view_t e;
                if (prime_dict_entry(d, first + k, &e) &&
                    !add_arc(l, i, j + 1, first + k, e.pos, e.cost))
                    return false;
            }
        }
        prime_dict_pos_t pos = {m->unknown_pos, m->unknown_pos};
        if (!add_arc(l, i, i + 1, UINT32_MAX, pos, 20000))
            return false;
    }
    for (uint32_t i = l->heads[l->end]; i; i = l->paths[i].sibling) {
        const path_t *p = &l->paths[i];
        int32_t score = p->cost + (int32_t)connection(d, p->rid, l->right);
        if (l->end == l->f->length)
            score += d->penalties[2u * p->rid + 1];
        insert(best, count, l->limit, (ranked_t){i, score});
    }
    return *count != 0;
}

static bool unpack(lattice_t *l, unsigned begin, uint32_t last, bool split, jp_word_t *word)
{
    jp_frame_t *f = l->f;
    const prime_dict_t *d = &l->ctx->method->dict;
    uint32_t stack[JP_MAX_READING];
    unsigned depth = 0;
    for (uint32_t i = last; i && l->paths[i].begin >= begin; i = l->paths[i].prev)
        stack[depth++] = i;
    *word = (jp_word_t){f->text.len, 0, l->paths[stack[depth - 1]].lid, l->paths[last].rid};
    while (depth) {
        const path_t *p = &l->paths[stack[--depth]];
        if (split &&
            (!f->count || prime_dict_is_boundary(d, f->segments[f->count - 1].word.rid, p->lid))) {
            jp_segment_t *s = &f->segments[f->count++];
            s->begin = p->begin;
            s->word = (jp_word_t){f->text.len, 0, p->lid, p->rid};
        }
        char fallback[4];
        prime_dict_entry_view_t e;
        if (!prime_dict_entry(d, p->entry, &e)) {
            e.text_len = prime_utf8_encode(f->reading[p->begin], fallback);
            e.text = fallback;
        }
        if (!prime_buf_append(l->ctx->engine, &f->text, e.text, e.text_len))
            return false;
        if (split) {
            jp_segment_t *s = &f->segments[f->count - 1];
            s->end = p->end;
            s->word.rid = p->rid;
            s->word.size = f->text.len - s->word.offset;
        }
    }
    word->size = f->text.len - word->offset;
    return true;
}

bool jp_sentence(prime_context_t *c, jp_frame_t *f)
{
    lattice_t l = {.ctx = c, .f = f, .end = f->length, .limit = 1};
    ranked_t best;
    unsigned n = 0;
    jp_word_t word;
    f->focus = f->count = 0;
    bool ok = search(&l, &best, &n) && unpack(&l, 0, best.index, true, &word);
    prime_free(c->engine, l.paths);
    return ok;
}

bool jp_resegment(prime_context_t *c, jp_frame_t *f, unsigned index, bool pair)
{
    jp_segment_t *s = &f->segments[index];
    unsigned next = index + 1 + pair;
    lattice_t l = {.ctx = c,
                   .f = f,
                   .limit = 1,
                   .begin = s->begin,
                   .cut = pair ? s->end : 0,
                   .end = f->segments[next - 1].end,
                   .left = index ? f->segments[index - 1].word.rid : 0,
                   .right = next < f->count ? f->segments[next].word.lid : 0};
    ranked_t best;
    unsigned n = 0;
    bool ok = search(&l, &best, &n);
    if (ok) {
        uint32_t left_end = best.index;
        if (pair) {
            while (l.paths[left_end].end > l.cut)
                left_end = l.paths[left_end].prev;
            ok = unpack(&l, l.cut, best.index, false, &s[1].word);
        }
        if (ok)
            ok = unpack(&l, s->begin, left_end, false, &s->word);
    }
    prime_free(c->engine, l.paths);
    return ok;
}

static void option(jp_frame_t *f, jp_word_t word)
{
    for (unsigned i = 0; i < f->noptions; ++i) {
        jp_word_t o = f->options[i];
        if (word.size == o.size &&
            !memcmp(f->text.data + word.offset, f->text.data + o.offset, word.size))
            return;
    }
    f->options[f->noptions++] = word;
}

bool jp_options(prime_context_t *c, jp_frame_t *f)
{
    unsigned index = f->focus;
    jp_segment_t *s = &f->segments[index];
    lattice_t l = {.ctx = c,
                   .f = f,
                   .begin = s->begin,
                   .end = s->end,
                   .limit = JP_LOCAL_PATHS,
                   .left = index ? f->segments[index - 1].word.rid : 0,
                   .right = index + 1 < f->count ? f->segments[index + 1].word.lid : 0};
    ranked_t best[JP_LOCAL_PATHS];
    unsigned n = 0;
    f->noptions = f->selected = 0;
    option(f, s->word);
    bool ok = search(&l, best, &n);
    for (unsigned i = 0; ok && i < n; ++i) {
        jp_word_t word;
        ok = unpack(&l, l.begin, best[i].index, false, &word);
        if (ok)
            option(f, word);
    }
    prime_free(c->engine, l.paths);
    jp_word_t kana;
    if (!ok || !jp_script(c, f, s->begin, s->end, PRIME_ACTION_TO_HIRAGANA, &kana))
        return false;
    option(f, kana);
    s->word = f->options[0];
    return true;
}
