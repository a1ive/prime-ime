/* SPDX-License-Identifier: MPL-2.0 */
/*
 * User dictionaries ([ime] learning, plan.md §6).
 *
 * Each method has one, shared by all contexts of the engine: entries map an
 * engine-defined key (table: the code; phonetic: the input letters;
 * Japanese: the reading) to the text the user chose, with a use count and
 * the per-dictionary clock at the last use. Lookups rank texts by frequency
 * and recency within a key; engines move them to the front of their candidates.
 *
 * It is saved to user/<id>.dict through host.write_file, which replaces the
 * file through a temporary copy (user/<id>.dict.tmp). Saves are throttled
 * (save_interval) and forced when the last context closes. Loading prefers
 * user/<id>.dict and falls back to the temporary file when the main file is
 * missing or damaged; a file that cannot be read at all blocks saving, so a
 * dictionary that merely failed to load is never overwritten.
 *
 * File format, little endian, checked completely before use:
 *
 *   header (32 bytes)  "PRIMEUSR", u32 version (1), u32 count, u32 clock,
 *                      u32 data size, u32 CRC-32, u32 0
 *                      (the CRC covers the header's first 24 bytes and the data)
 *   data               count x { u32 tick, u32 uses, u8 key length,
 *                      u8 text length, key, text }
 *
 * Keys and texts are non-empty UTF-8 without control characters; keys are
 * unique per text, ticks do not exceed the clock.
 */
#include <string.h>

#include "prime_internal.h"
#include "prime_utf8.h"

#define USER_MAGIC "PRIMEUSR"
#define USER_VERSION 1u
#define USER_HEADER 32u
#define USER_ENTRY_FIXED 10u

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t user_crc(const uint8_t *p, size_t size)
{
    return prime_crc32(prime_crc32(0, p, 24), p + USER_HEADER, size - USER_HEADER);
}

static const char *entry_key(const prime_user_entry_t *x)
{
    return x->data;
}

static const char *entry_text(const prime_user_entry_t *x)
{
    return x->data + x->key_len;
}

/* Non-empty, valid UTF-8, no control characters. */
static bool valid_utf8(const char *s, size_t n)
{
    if (!n)
        return false;
    for (size_t i = 0; i < n;) {
        uint32_t cp;
        size_t l = prime_utf8_decode(s + i, n - i, &cp);
        if (cp < 0x20 || cp == 0x7f || (cp == PRIME_UTF8_REPLACEMENT &&
                                        !(l == 3 && (uint8_t)s[i] == 0xef)))
            return false;
        i += l;
    }
    return true;
}

static bool same(const prime_user_entry_t *x, const char *key, size_t klen, const char *text,
                 size_t tlen)
{
    return x->key_len == klen && x->text_len == tlen && memcmp(entry_key(x), key, klen) == 0 &&
           memcmp(entry_text(x), text, tlen) == 0;
}

void prime_user_free(prime_engine_t *e, prime_user_dict_t *u)
{
    for (uint32_t i = 0; i < u->count; i++)
        prime_free(e, u->v[i]);
    prime_free(e, u->v);
    u->v = NULL;
    u->count = u->cap = 0;
    u->clock = 0;
    u->dirty = false;
}

static prime_user_entry_t *entry_new(prime_engine_t *e, const char *key, size_t klen,
                                     const char *text, size_t tlen)
{
    prime_user_entry_t *x = prime_alloc(e, sizeof(*x) + klen + tlen);
    if (!x)
        return NULL;
    x->tick = 0;
    x->uses = 0;
    x->key_len = (uint8_t)klen;
    x->text_len = (uint8_t)tlen;
    memcpy(x->data, key, klen);
    memcpy(x->data + klen, text, tlen);
    return x;
}

static bool reserve(prime_engine_t *e, prime_user_dict_t *u, uint32_t n)
{
    if (n <= u->cap)
        return true;
    uint32_t cap = u->cap ? u->cap * 2 : 64;
    while (cap < n)
        cap *= 2;
    if (cap > PRIME_USER_MAX_ENTRIES)
        cap = PRIME_USER_MAX_ENTRIES;
    prime_user_entry_t **v = prime_alloc(e, cap * sizeof(*v));
    if (!v)
        return false;
    if (u->count)
        memcpy(v, u->v, u->count * sizeof(*v));
    prime_free(e, u->v);
    u->v = v;
    u->cap = cap;
    return true;
}

prime_status_t prime_user_parse(prime_engine_t *e, prime_user_dict_t *u, const void *data,
                                size_t size)
{
    const uint8_t *p = data;
    prime_user_dict_t t;

    memset(&t, 0, sizeof(t));
    if (size < USER_HEADER || memcmp(p, USER_MAGIC, 8) != 0 || rd32(p + 8) != USER_VERSION ||
        rd32(p + 28) != 0)
        return PRIME_E_FORMAT;
    uint32_t count = rd32(p + 12), clock = rd32(p + 16), dsize = rd32(p + 20);
    if (count > PRIME_USER_MAX_ENTRIES || dsize != size - USER_HEADER ||
        user_crc(p, size) != rd32(p + 24))
        return PRIME_E_FORMAT;

    prime_status_t st = PRIME_E_FORMAT;
    if (count && !reserve(e, &t, count))
        return PRIME_E_NOMEM;
    /* A shared dictionary is revalidated at every merge. Index key/text
     * pairs in a half-full table instead of comparing every pair of entries.
     * Zero denotes a free slot; indices fit in 16 bits (4096 entries). */
    uint32_t slots = 1;
    while (slots < count * 2)
        slots *= 2;
    uint16_t *seen = NULL;
    if (count) {
        seen = prime_alloc(e, slots * sizeof(*seen));
        if (!seen) {
            prime_user_free(e, &t);
            return PRIME_E_NOMEM;
        }
        memset(seen, 0, slots * sizeof(*seen));
    }
    size_t pos = USER_HEADER;
    for (uint32_t i = 0; i < count; i++) {
        if (size - pos < USER_ENTRY_FIXED)
            goto fail;
        uint32_t tick = rd32(p + pos), uses = rd32(p + pos + 4);
        size_t klen = p[pos + 8], tlen = p[pos + 9];
        pos += USER_ENTRY_FIXED;
        if (size - pos < klen + tlen || tick > clock || !uses)
            goto fail;
        const char *key = (const char *)p + pos, *text = key + klen;
        if (!valid_utf8(key, klen) || !valid_utf8(text, tlen))
            goto fail;
        uint32_t slot = prime_crc32(0, p + pos - 2, 2 + klen + tlen) & (slots - 1);
        while (seen[slot]) {
            if (same(t.v[seen[slot] - 1], key, klen, text, tlen))
                goto fail;
            slot = (slot + 1) & (slots - 1);
        }
        seen[slot] = (uint16_t)(i + 1);
        prime_user_entry_t *x = entry_new(e, key, klen, text, tlen);
        if (!x) {
            st = PRIME_E_NOMEM;
            goto fail;
        }
        x->tick = tick;
        x->uses = uses;
        t.v[t.count++] = x;
        pos += klen + tlen;
    }
    if (pos != size)
        goto fail;
    t.clock = clock;
    t.state = PRIME_USER_READY;
    prime_free(e, seen);
    prime_user_free(e, u);
    *u = t;
    return PRIME_OK;
fail:
    prime_free(e, seen);
    prime_user_free(e, &t);
    return st;
}

prime_status_t prime_user_serialize(prime_engine_t *e, const prime_user_dict_t *u, void **data,
                                    size_t *size)
{
    size_t n = USER_HEADER;
    for (uint32_t i = 0; i < u->count; i++)
        n += USER_ENTRY_FIXED + u->v[i]->key_len + u->v[i]->text_len;
    uint8_t *p = prime_alloc(e, n);
    if (!p)
        return PRIME_E_NOMEM;
    size_t pos = USER_HEADER;
    for (uint32_t i = 0; i < u->count; i++) {
        const prime_user_entry_t *x = u->v[i];
        wr32(p + pos, x->tick);
        wr32(p + pos + 4, x->uses);
        p[pos + 8] = x->key_len;
        p[pos + 9] = x->text_len;
        memcpy(p + pos + USER_ENTRY_FIXED, x->data, (size_t)x->key_len + x->text_len);
        pos += USER_ENTRY_FIXED + x->key_len + x->text_len;
    }
    memcpy(p, USER_MAGIC, 8);
    wr32(p + 8, USER_VERSION);
    wr32(p + 12, u->count);
    wr32(p + 16, u->clock);
    wr32(p + 20, (uint32_t)(n - USER_HEADER));
    wr32(p + 28, 0);
    wr32(p + 24, user_crc(p, n));
    *data = p;
    *size = n;
    return PRIME_OK;
}

/* Renumber the ticks 1..count in use order before the clock overflows. */
static void renumber(prime_user_dict_t *u)
{
    for (uint32_t i = 1; i < u->count; i++) {
        prime_user_entry_t *x = u->v[i];
        uint32_t j = i;
        while (j > 0 && u->v[j - 1]->tick > x->tick) {
            u->v[j] = u->v[j - 1];
            j--;
        }
        u->v[j] = x;
    }
    for (uint32_t i = 0; i < u->count; i++)
        u->v[i]->tick = i + 1;
    u->clock = u->count;
}

bool prime_user_learn(prime_engine_t *e, prime_user_dict_t *u, const char *key, size_t klen,
                      const char *text, size_t tlen)
{
    if (u->state != PRIME_USER_READY || !klen || !tlen || klen > PRIME_USER_MAX_KEY ||
        tlen > PRIME_USER_MAX_TEXT || !valid_utf8(key, klen) || !valid_utf8(text, tlen))
        return true; /* nothing to learn */
    if (u->clock >= UINT32_MAX - 1)
        renumber(u);
    for (uint32_t i = 0; i < u->count; i++) {
        prime_user_entry_t *x = u->v[i];
        if (same(x, key, klen, text, tlen)) {
            x->tick = ++u->clock;
            if (x->uses < UINT32_MAX)
                x->uses++;
            u->dirty = true;
            return true;
        }
    }
    prime_user_entry_t *x = entry_new(e, key, klen, text, tlen);
    if (!x)
        return false;
    if (u->count >= PRIME_USER_MAX_ENTRIES) {
        /* Replace the least recently used entry. */
        uint32_t lru = 0;
        for (uint32_t i = 1; i < u->count; i++) {
            if (u->v[i]->tick < u->v[lru]->tick)
                lru = i;
        }
        prime_free(e, u->v[lru]);
        u->v[lru] = u->v[--u->count];
    } else if (!reserve(e, u, u->count + 1)) {
        prime_free(e, x);
        return false;
    }
    x->tick = ++u->clock;
    x->uses = 1;
    u->v[u->count++] = x;
    u->dirty = true;
    return true;
}

/* Approximate 8 * log2(uses) by linear interpolation between powers
 * of two. Cap the influence of large (including legacy) counts, not the
 * stored count. Lose one doubling per 64 subsequent learning events and
 * give the last few picks a small bonus. No wall clock or floating point. */
static uint32_t user_score(uint32_t uses, uint32_t age)
{
    if (uses > 64)
        uses = 64;
    uint32_t base = 1, score = 0;
    while (base * 2 <= uses) {
        base *= 2;
        score += 8;
    }
    score += (uses - base) * 8 / base;
    if (age < 3)
        score += 4u >> age;
    return score > age / 8 ? score - age / 8 : 0;
}

/* Keep full input ahead of shorter prefixes even when the hit list fills. */
static bool outranks(const prime_user_hit_t *a, const prime_user_hit_t *b)
{
    if (a->key_len != b->key_len)
        return a->key_len > b->key_len;
    if (a->score != b->score)
        return a->score > b->score;
    return a->tick > b->tick;
}

static void add_hit(prime_user_hit_t *out, uint32_t *n, uint32_t max,
                    const prime_user_entry_t *x, uint32_t age)
{
    prime_user_hit_t hit = { entry_text(x), x->text_len, x->key_len, x->tick,
                             user_score(x->uses, age) };
    uint32_t pos = *n;
    if (pos == max) {
        if (!outranks(&hit, &out[pos - 1]))
            return;
        pos--;
    } else {
        (*n)++;
    }
    while (pos && outranks(&hit, &out[pos - 1])) {
        out[pos] = out[pos - 1];
        pos--;
    }
    out[pos] = hit;
}

static const prime_user_dict_t *active_user(const prime_context_t *c)
{
    if (c->private_input || !c->method || !c->engine->learning ||
        c->method->user.state != PRIME_USER_READY)
        return NULL;
    return &c->method->user;
}

uint32_t prime_ctx_user_lookup(const prime_context_t *c, const char *key, size_t klen,
                               prime_user_hit_t *out, uint32_t max)
{
    const prime_user_dict_t *u = active_user(c);
    uint32_t n = 0;
    if (!u || !max)
        return 0;
    for (uint32_t i = 0; i < u->count; i++) {
        const prime_user_entry_t *x = u->v[i];
        if (x->key_len == klen && memcmp(entry_key(x), key, klen) == 0)
            add_hit(out, &n, max, x, u->clock - x->tick);
    }
    return n;
}

uint32_t prime_ctx_user_prefixes(const prime_context_t *c, const char *s, size_t len,
                                 prime_user_hit_t *out, uint32_t max)
{
    const prime_user_dict_t *u = active_user(c);
    uint32_t n = 0;
    if (!u || !max)
        return 0;
    for (uint32_t i = 0; i < u->count; i++) {
        const prime_user_entry_t *x = u->v[i];
        if (x->key_len <= len && memcmp(entry_key(x), s, x->key_len) == 0)
            add_hit(out, &n, max, x, u->clock - x->tick);
    }
    return n;
}

bool prime_ctx_learning(const prime_context_t *c)
{
    return active_user(c) != NULL;
}

void prime_context_set_private(prime_context_t *c, bool private_input)
{
    if (private_input || !c->preedit.len)
        c->private_input = private_input;
}

void prime_ctx_learn(prime_context_t *c, const char *key, size_t klen, const char *text1,
                     size_t len1, const char *text2, size_t len2)
{
    size_t tlen = len1 + len2;
    if (!prime_ctx_learning(c) || !klen || !tlen || klen > PRIME_USER_MAX_KEY ||
        tlen > PRIME_USER_MAX_TEXT || c->nlearn >= PRIME_LEARN_MAX ||
        sizeof(c->learn_buf) - c->learn_used < klen + tlen)
        return;
    char *p = c->learn_buf + c->learn_used;
    memcpy(p, key, klen);
    if (len1)
        memcpy(p + klen, text1, len1);
    if (len2)
        memcpy(p + klen + len1, text2, len2);
    c->learn[c->nlearn].offset = (uint16_t)c->learn_used;
    c->learn[c->nlearn].key_len = (uint8_t)klen;
    c->learn[c->nlearn].text_len = (uint8_t)tlen;
    c->nlearn++;
    c->learn_used += (uint32_t)(klen + tlen);
}

/* ------------------------------------------------------------ engine */

static void user_path(const prime_method_t *m, char *path, bool temp)
{
    size_t n = strlen(m->id);
    memcpy(path, "user/", 5);
    memcpy(path + 5, m->id, n);
    memcpy(path + 5 + n, ".dict", 6);
    if (temp)
        memcpy(path + 10 + n, PRIME_TEMP_SUFFIX, sizeof(PRIME_TEMP_SUFFIX));
}

#define USER_PATH_MAX (5 + PRIME_ID_MAX + 5 + sizeof(PRIME_TEMP_SUFFIX))

/* Read one candidate file into u: PRIME_OK, NOT_FOUND, FORMAT, NOMEM or IO. */
static prime_status_t load_file(prime_method_t *m, bool temp)
{
    prime_engine_t *e = m->engine;
    char path[USER_PATH_MAX];
    void *data = NULL;
    size_t size = 0;

    user_path(m, path, temp);
    prime_status_t st = e->host.read_file(e->host.user, path, &data, &size);
    if (st != PRIME_OK)
        return st;
    st = prime_user_parse(e, &m->user, data, size);
    if (e->host.free_file)
        e->host.free_file(e->host.user, data);
    if (st == PRIME_E_FORMAT)
        prime_log(e, m->id, ": damaged user dictionary ", path);
    return st;
}

/* Called when a method opens with learning on, or learning is turned on. */
void prime_user_load(prime_method_t *m)
{
    prime_user_dict_t *u = &m->user;
    if (u->state != PRIME_USER_UNLOADED || !m->ready)
        return;
    if (m->engine->shared_user || !m->engine->host.read_file) {
        u->state = PRIME_USER_READY;
        return;
    }
    prime_status_t st = load_file(m, false);
    if (st == PRIME_E_NOT_FOUND || st == PRIME_E_FORMAT) {
        prime_status_t tst = load_file(m, true);
        if (tst == PRIME_OK)
            u->recovered = true;
        if (tst == PRIME_OK || tst == PRIME_E_NOMEM || tst == PRIME_E_IO)
            st = tst;
        else if (st == PRIME_E_FORMAT)
            st = PRIME_E_NOT_FOUND; /* start over; the damaged file is replaced */
    }
    if (st == PRIME_OK || st == PRIME_E_NOT_FOUND) {
        u->state = PRIME_USER_READY;
    } else {
        /* Unreadable (I/O error, out of memory): learn nothing and never
         * overwrite what may be a good file. */
        u->state = PRIME_USER_BLOCKED;
        prime_log(m->engine, m->id, ": cannot read the user dictionary", NULL);
    }
}

void prime_engine_set_learning(prime_engine_t *e, bool on)
{
    e->learning = on;
    if (!on)
        return;
    for (uint32_t i = 0; i < e->method_count; i++)
        prime_user_load(e->methods[i]);
}

bool prime_engine_learning(const prime_engine_t *e)
{
    return e->learning;
}

bool prime_engine_user_dirty(const prime_engine_t *e)
{
    for (uint32_t i = 0; i < e->method_count; i++) {
        if (e->methods[i]->user.dirty)
            return true;
    }
    return false;
}

prime_status_t prime_engine_save_user(prime_engine_t *e, uint32_t now, bool force)
{
    if (e->shared_user)
        return PRIME_E_UNSUPPORTED;
    if (!prime_engine_user_dirty(e)) {
        e->dirty_seen = false;
        return PRIME_OK;
    }
    if (!e->host.write_file)
        return PRIME_OK; /* learning stays in memory */
    if (!force) {
        if (!e->dirty_seen) {
            e->dirty_seen = true;
            e->dirty_since = now;
        }
        if (now - e->dirty_since < e->save_interval_ms)
            return PRIME_OK;
    }
    prime_status_t first = PRIME_OK;
    for (uint32_t i = 0; i < e->method_count; i++) {
        prime_method_t *m = e->methods[i];
        if (!m->user.dirty)
            continue;
        void *data;
        size_t size;
        char path[USER_PATH_MAX];
        user_path(m, path, false);
        prime_status_t st = PRIME_OK;
        if (m->user.recovered) {
            st = e->host.restore_file ? e->host.restore_file(e->host.user, path)
                                      : PRIME_E_UNSUPPORTED;
            if (st == PRIME_OK)
                m->user.recovered = false;
        }
        if (st == PRIME_OK)
            st = prime_user_serialize(e, &m->user, &data, &size);
        if (st == PRIME_OK) {
            st = e->host.write_file(e->host.user, path, data, size);
            prime_free(e, data);
        }
        if (st == PRIME_OK) {
            m->user.dirty = false;
        } else {
            if (!e->save_error_logged)
                prime_log(e, m->id, ": cannot save the user dictionary (read-only media?)",
                          NULL);
            e->save_error_logged = true;
            if (first == PRIME_OK)
                first = st;
        }
    }
    /* Failed saves are retried one interval later. */
    e->dirty_seen = first != PRIME_OK;
    e->dirty_since = now;
    if (first == PRIME_OK)
        e->save_error_logged = false;
    return first;
}

prime_status_t prime_engine_clear_user(prime_engine_t *e, uint32_t index)
{
    if (index >= e->method_count)
        return PRIME_E_NOT_FOUND;
    prime_method_t *m = e->methods[index];
    if (m->image)
        return PRIME_E_BUSY;
    if (e->shared_user) {
        m->changes.len = 0;
        m->clear_pending = true;
    }
    /* Saved as an empty file, also over one that could not be read. */
    prime_user_free(e, &m->user);
    m->user.state = PRIME_USER_READY;
    m->user.dirty = true;
    return PRIME_OK;
}

prime_status_t prime_engine_enable_shared_user(prime_engine_t *e)
{
    if (e->method_count || e->context_count)
        return PRIME_E_BUSY;
    e->shared_user = e->learning = true;
    return PRIME_OK;
}

bool prime_engine_method_dirty(const prime_engine_t *e, uint32_t index)
{
    return index < e->method_count && e->methods[index]->user.dirty;
}

prime_status_t prime_engine_merge_user(prime_engine_t *e, uint32_t index, const void *file,
                                       size_t size, const void **image, size_t *image_size)
{
    if (!e->shared_user || index >= e->method_count || (!file && size) || !image || !image_size)
        return PRIME_E_INVALID;
    *image = NULL;
    *image_size = 0;
    prime_method_t *m = e->methods[index];
    if (m->image)
        return PRIME_E_BUSY;
    prime_user_dict_t next = {0};
    next.state = PRIME_USER_READY;
    if (file && !m->clear_pending) {
        prime_status_t st = prime_user_parse(e, &next, file, size);
        if (st != PRIME_OK)
            return st;
    }
    /* Deleting the file is a privacy reset. Never republish outstanding
     * picks from the old file after noticing its removal. */
    if (!file && m->had_file)
        m->changes.len = 0;
    for (size_t pos = 0; pos < m->changes.len;) {
        const char *p = m->changes.data + pos;
        size_t k = (uint8_t)p[0], t = (uint8_t)p[1];
        if (!prime_user_learn(e, &next, p + 2, k, p + 2 + k, t)) {
            prime_user_free(e, &next);
            return PRIME_E_NOMEM;
        }
        pos += 2 + k + t;
    }
    next.dirty = m->clear_pending || m->changes.len != 0;
    if (next.dirty) {
        prime_status_t st = prime_user_serialize(e, &next, &m->image, image_size);
        if (st != PRIME_OK) {
            prime_user_free(e, &next);
            return st;
        }
        m->writing = m->changes.len;
        *image = m->image;
    }
    m->had_file = file != NULL;
    prime_user_free(e, &m->user);
    m->user = next;
    return PRIME_OK;
}

void prime_engine_finish_user(prime_engine_t *e, uint32_t index, bool saved)
{
    if (index >= e->method_count)
        return;
    prime_method_t *m = e->methods[index];
    if (!m->image)
        return;
    if (saved) {
        if (m->writing < m->changes.len)
            memmove(m->changes.data, m->changes.data + m->writing, m->changes.len - m->writing);
        m->changes.len -= m->writing;
        m->user.dirty = m->changes.len != 0;
        m->clear_pending = false;
        m->had_file = true;
    }
    prime_free(e, m->image);
    m->image = NULL;
    m->writing = 0;
}

/* Apply what the call learned (it succeeded). */
void prime_ctx_learn_apply(prime_context_t *c)
{
    for (uint32_t i = 0; i < c->nlearn && c->method; i++) {
        const char *p = c->learn_buf + c->learn[i].offset;
        size_t k = c->learn[i].key_len, t = c->learn[i].text_len;
        prime_buf_t *b = &c->method->changes;
        /* Bounded even if the user directory remains unwritable. */
        if (c->engine->shared_user &&
            (b->len + 2 + k + t > 65536 || !prime_buf_reserve(c->engine, b, b->len + 2 + k + t)))
            break;
        if (prime_user_learn(c->engine, &c->method->user, p, k, p + k, t) &&
            c->engine->shared_user) {
            b->data[b->len++] = (char)k;
            b->data[b->len++] = (char)t;
            memcpy(b->data + b->len, p, k + t);
            b->len += k + t;
        }
    }
    c->nlearn = 0;
    c->learn_used = 0;
}
