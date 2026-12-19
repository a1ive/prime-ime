/* SPDX-License-Identifier: MPL-2.0 */
/* Buffers, preedit / commit text and the candidate list of a context. */
#include <string.h>

#include "prime_internal.h"

void *prime_alloc(prime_engine_t *e, size_t size)
{
    return e->host.alloc(e->host.user, size ? size : 1);
}

void prime_free(prime_engine_t *e, void *p)
{
    if (p)
        e->host.free(e->host.user, p);
}

bool prime_buf_reserve(prime_engine_t *e, prime_buf_t *b, size_t need)
{
    if (need <= b->cap)
        return true;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < need)
        cap *= 2;
    char *p = prime_alloc(e, cap);
    if (!p)
        return false;
    if (b->len)
        memcpy(p, b->data, b->len);
    prime_free(e, b->data);
    b->data = p;
    b->cap = cap;
    return true;
}

bool prime_buf_set(prime_engine_t *e, prime_buf_t *b, const char *s, size_t n)
{
    b->len = 0;
    return prime_buf_append(e, b, s, n);
}

bool prime_buf_append(prime_engine_t *e, prime_buf_t *b, const char *s, size_t n)
{
    /* Keep one byte for a terminating NUL (convenient for debugging). */
    if (!prime_buf_reserve(e, b, b->len + n + 1))
        return false;
    if (n)
        memmove(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
    return true;
}

void prime_buf_free(prime_engine_t *e, prime_buf_t *b)
{
    prime_free(e, b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

/* The helpers below record allocation failures in c->oom, so an engine can
 * tell that a recomputation was incomplete and roll the call back. */
bool prime_ctx_commit_append(prime_context_t *c, const char *s, size_t n)
{
    if (prime_buf_append(c->engine, &c->commit, s, n))
        return true;
    c->oom = true;
    return false;
}

bool prime_ctx_set_preedit(prime_context_t *c, const char *s, size_t n)
{
    if (!n) {
        c->preedit.len = 0; /* clearing never allocates */
    } else if (!prime_buf_set(c->engine, &c->preedit, s, n)) {
        c->oom = true;
        return false;
    }
    c->cursor = (uint32_t)n;
    if (n) {
        c->seg[0].start = 0;
        c->seg[0].length = (uint32_t)n;
        c->seg[0].status = PRIME_SEGMENT_INPUT;
        c->seg_count = 1;
    } else {
        c->seg_count = 0;
    }
    return true;
}

void prime_ctx_clear_candidates(prime_context_t *c)
{
    c->cand_count = 0;
    c->highlight = 0;
    c->comments.len = 0;
}

bool prime_ctx_add_candidate(prime_context_t *c, const char *text, uint32_t text_len,
                             uint32_t cost, uint32_t node)
{
    if (c->cand_count == c->cand_cap) {
        if (c->cand_cap >= PRIME_MAX_CANDIDATES)
            return false;
        uint32_t cap = c->cand_cap ? c->cand_cap * 2 : 64;
        if (cap > PRIME_MAX_CANDIDATES)
            cap = PRIME_MAX_CANDIDATES;
        prime_cand_t *p = prime_alloc(c->engine, cap * sizeof(*p));
        if (!p) {
            c->oom = true;
            return false;
        }
        if (c->cand_count)
            memcpy(p, c->cands, c->cand_count * sizeof(*p));
        prime_free(c->engine, c->cands);
        c->cands = p;
        c->cand_cap = cap;
    }
    prime_cand_t *k = &c->cands[c->cand_count++];
    k->text = text;
    k->text_len = text_len;
    k->comment = 0;
    k->comment_len = 0;
    k->cost = cost;
    k->node = node;
    return true;
}

uint32_t prime_text_hash(const char *t, size_t n)
{
    uint32_t h = 2166136261u;
    while (n--) {
        h ^= (uint8_t)*t++;
        h *= 16777619u;
    }
    return h;
}

/* Add a candidate unless its text is already listed. */
bool prime_ctx_add_unique(prime_context_t *c, uint32_t *seen, bool compare_end,
                          const char *text, uint32_t len, uint32_t cost, uint32_t end)
{
    uint32_t mask = PRIME_MAX_CANDIDATES * 2 - 1;
    uint32_t h = prime_text_hash(text, len) & mask;
    while (seen[h]) {
        const prime_cand_t *k = &c->cands[seen[h] - 1];
        if ((!compare_end || k->node == end) && k->text_len == len &&
            memcmp(k->text, text, len) == 0)
            return false;
        h = (h + 1) & mask;
    }
    if (!prime_ctx_add_candidate(c, text, len, cost, end))
        return false;
    seen[h] = c->cand_count;
    return true;
}

bool prime_ctx_set_comment(prime_context_t *c, uint32_t index, const char *s, size_t n)
{
    if (index >= c->cand_count)
        return false;
    uint32_t off = (uint32_t)c->comments.len;
    if (!prime_buf_append(c->engine, &c->comments, s, n)) {
        c->oom = true;
        return false;
    }
    c->cands[index].comment = off;
    c->cands[index].comment_len = (uint32_t)n;
    return true;
}

void prime_ctx_set_highlight(prime_context_t *c, int64_t index)
{
    if (c->cand_count == 0 || index < 0)
        c->highlight = 0;
    else if (index >= (int64_t)c->cand_count)
        c->highlight = c->cand_count - 1;
    else
        c->highlight = (uint32_t)index;
}

/* An out-of-range target means there is no such page or digit. */
uint32_t prime_ctx_page_target(const prime_context_t *c, int dir)
{
    const prime_candidate_page_t *p = c->host_page;
    if (p)
        return dir > 0 ? p->end : (p->start ? p->previous : c->cand_count);
    uint32_t ps = c->method ? c->method->page_size : 5;
    uint32_t start = c->highlight - c->highlight % ps;
    return dir > 0 ? start + ps : (start ? start - ps : c->cand_count);
}

uint32_t prime_ctx_page_digit(const prime_context_t *c, uint32_t digit)
{
    const prime_candidate_page_t *p = c->host_page;
    uint32_t ps = c->method->page_size;
    uint32_t start = p ? p->start : c->highlight - c->highlight % ps;
    return digit < (p ? p->end - start : ps) ? start + digit : c->cand_count;
}

void prime_ctx_page(prime_context_t *c, int dir)
{
    uint32_t to = prime_ctx_page_target(c, dir);
    if (to < c->cand_count)
        c->highlight = to;
}

void prime_ctx_clear(prime_context_t *c)
{
    prime_ctx_set_preedit(c, "", 0);
    prime_ctx_clear_candidates(c);
}
