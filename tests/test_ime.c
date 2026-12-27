/* SPDX-License-Identifier: MPL-2.0 */
/* Host unit tests: *.dict builder and reader, engine / context API, the
 * table engine and the phonetic engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime.h"
#include "prime_internal.h"
#include "dictbuild.h"
#include "test.h"

/* --------------------------------------------------------- dictionary */

static const char test_tsv[] =
    "# test dictionary\n"
    "#! name = test\n"
    "#! license = CC0-1.0\n"
    "a\t工\t100\n"
    "a\t戈\t200\n"
    "aa\t式\t300\n"
    "aaaa\t工\t50\n"
    "ab\t节\t400\n"
    "abc\t基\t500\n"
    "abcd\t功\t600\n"
    "abcd\t攻\t650\n"
    "abce\t劝\t700\n"
    "b\t了\t10\n"
    "b\t子\t20\n"
    "b\t了\t30\n" /* duplicate text: dropped */
    "bn\t子\t20\n"
    "中文\t汉语\t1\n";

static void *build_dict(const char *src, size_t *size)
{
    prime_dictbuild_t *b = prime_dictbuild_new(PRIME_DICT_KIND_TABLE);
    void *data = NULL;
    *size = 0;
    if (prime_dictbuild_load(b, src, strlen(src), "test") == 0)
        prime_dictbuild_finish(b, &data, size);
    if (!data)
        fprintf(stderr, "build_dict: %s\n", prime_dictbuild_error(b));
    prime_dictbuild_free(b);
    return data;
}

static const char *entry_text(const prime_dict_t *d, uint32_t key, uint32_t i, char *buf)
{
    uint32_t first, n = prime_dict_key_entries(d, key, &first);
    prime_dict_entry_view_t e;
    buf[0] = '\0';
    if (i < n && prime_dict_entry(d, first + i, &e)) {
        memcpy(buf, e.text, e.text_len);
        buf[e.text_len] = '\0';
    }
    return buf;
}

typedef struct {
    const prime_dict_t *d;
    char keys[16][32];
    uint32_t depth[16];
    int n;
} visit_t;

static bool visit_cb(void *user, uint32_t key, uint32_t node, uint32_t depth)
{
    visit_t *v = user;
    (void)key;
    if (v->n < 16) {
        prime_dict_node_path(v->d, node, v->keys[v->n], sizeof(v->keys[0]));
        v->depth[v->n] = depth;
        v->n++;
    }
    return true;
}

static bool count_cb(void *user, uint32_t key, uint32_t node, uint32_t depth)
{
    (void)key;
    (void)node;
    (void)depth;
    (*(unsigned *)user)++;
    return true;
}

static void test_dict_corruption(const uint8_t *good, size_t size)
{
    uint8_t *buf = malloc(size + 8);
    prime_dict_t d;
    static const char *const keys[] = { "a", "aa", "aaaa", "abcd", "b", "bn", "中文", "zz" };

    /* Check metadata arithmetic on its own, without constructing a file. */
    prime_dict_section_t trie = { .count = 1, .size = sizeof(prime_dict_da_unit_t) };
    prime_dict_section_t link = { .count = 1, .size = 2 };
    prime_dict_section_t index = { .count = 2, .size = 8 };
    CHECK(prime_dict_index_sizes_valid(1, 1, &trie, &link, &index));
    CHECK(!prime_dict_index_sizes_valid(1, 410, &trie, &link, &index));
    link.size = 4;
    CHECK(prime_dict_index_sizes_valid(1, 410, &trie, &link, &index));
    index.count = UINT32_MAX / 4 + 3;
    CHECK(!prime_dict_index_sizes_valid(index.count - 1, 1, &trie, &link, &index));
    index.count = index.size = 0;
    CHECK(!prime_dict_index_sizes_valid(UINT32_MAX, 1, &trie, &link, &index));
    index.count = 2;
    index.size = 8;
    trie.count = link.count = UINT32_MAX / 4 + 2;
    CHECK(!prime_dict_index_sizes_valid(1, 410, &trie, &link, &index));

    /* Truncation and checksum. */
    memcpy(buf, good, size);
    CHECK(prime_dict_open(&d, buf, size - 1, 0) == PRIME_E_FORMAT);
    CHECK(prime_dict_open(&d, buf, 10, 0) == PRIME_E_FORMAT);
    buf[size - 1] ^= 0x40;
    CHECK(prime_dict_open(&d, buf, size, PRIME_DICT_OPEN_VERIFY_CHECKSUM) == PRIME_E_FORMAT);
    memcpy(buf, good, size);
    buf[0] = 'X';
    CHECK(prime_dict_open(&d, buf, size, 0) == PRIME_E_FORMAT);

    /* Random damage without the checksum: open may succeed, but queries
     * must stay in bounds and terminate. */
    unsigned seed = 1;
    unsigned opened = 0;
    for (int round = 0; round < 3000; round++) {
        memcpy(buf, good, size);
        int flips = 1 + round % 4;
        for (int i = 0; i < flips; i++) {
            seed = seed * 1103515245u + 12345u;
            size_t pos = (seed >> 8) % size;
            seed = seed * 1103515245u + 12345u;
            buf[pos] ^= (uint8_t)(1u << ((seed >> 16) % 8));
        }
        if (prime_dict_open(&d, buf, size, 0) != PRIME_OK)
            continue;
        opened++;
        for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
            uint32_t ki, first;
            if (prime_dict_lookup(&d, keys[k], strlen(keys[k]), &ki)) {
                uint32_t n = prime_dict_key_entries(&d, ki, &first);
                for (uint32_t i = 0; i < n; i++) {
                    prime_dict_entry_view_t e;
                    CHECK(prime_dict_entry(&d, first + i, &e));
                    CHECK(e.text >= d.strings && e.text + e.text_len <= d.strings + d.strings_size);
                }
            }
        }
        unsigned count = 0;
        prime_dict_predict(&d, PRIME_DICT_ROOT, count_cb, &count);
        CHECK(count <= d.unit_count);
        char path[256];
        for (uint32_t u = 0; u < d.unit_count; u++)
            prime_dict_node_path(&d, u, path, sizeof(path));
    }
    CHECK(opened > 0);
    free(buf);
}

/* ------------------------------------------- prefix enumeration (LINK) */

static char *dupstr(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p)
        memcpy(p, s, n);
    return p;
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

typedef struct {
    const prime_dict_t *d;
    char **got;
    size_t n, cap;
    bool depth_ok;
    size_t prefix_syms;
} collect_t;

static bool collect_cb(void *user, uint32_t key, uint32_t node, uint32_t depth)
{
    collect_t *c = user;
    char path[PRIME_DICT_MAX_KEY_LEN * 4 + 1];
    size_t len = prime_dict_node_path(c->d, node, path, sizeof(path));
    uint32_t k;
    c->depth_ok &= prime_utf8_count(path, len) == c->prefix_syms + depth;
    c->depth_ok &= prime_dict_lookup(c->d, path, len, &k) && k == key;
    if (c->n < c->cap)
        c->got[c->n] = dupstr(path);
    c->n++;
    return true;
}

/*
 * Random keys over nsym symbols: prefix enumeration must return exactly
 * the keys with that prefix, in code point order, with correct depths.
 * nsym <= 254 gives 8-bit LINK pairs, larger alphabets 16-bit pairs.
 */
static void test_predict_random(uint32_t nsym, uint32_t nkeys, unsigned seed)
{
    char **keys = calloc(nkeys, sizeof(*keys));
    size_t tsv_cap = (size_t)nkeys * 32 + 64, tsv_len = 0;
    char *tsv = malloc(tsv_cap);

    for (uint32_t i = 0; i < nkeys; i++) {
        char k[64];
        size_t kl = 0;
        seed = seed * 1103515245u + 12345u;
        uint32_t len = 1 + (seed >> 16) % 5;
        for (uint32_t j = 0; j < len; j++) {
            seed = seed * 1103515245u + 12345u;
            /* Skewed: low symbols are common, so prefixes share subtrees. */
            uint32_t r = (seed >> 8) % nsym;
            uint32_t sym = r % (j == 0 ? nsym : 1 + nsym / 4);
            kl += prime_utf8_encode(0x4e00 + sym, k + kl);
        }
        k[kl] = '\0';
        keys[i] = dupstr(k);
    }
    qsort(keys, nkeys, sizeof(*keys), cmp_str);
    uint32_t n = 0;
    for (uint32_t i = 0; i < nkeys; i++) {
        if (n && strcmp(keys[n - 1], keys[i]) == 0) {
            free(keys[i]);
            continue;
        }
        keys[n++] = keys[i];
    }
    for (uint32_t i = 0; i < n; i++)
        tsv_len += (size_t)snprintf(tsv + tsv_len, tsv_cap - tsv_len, "%s\tx%u\t%u\n", keys[i],
                                    i, i % 1000);

    size_t size;
    void *data = build_dict(tsv, &size);
    prime_dict_t d;
    CHECK(data && prime_dict_open(&d, data, size, PRIME_DICT_OPEN_VERIFY_CHECKSUM) == PRIME_OK);
    if (!data) {
        free(tsv);
        return;
    }
    CHECK(d.link_size == (d.alphabet_count <= PRIME_DICT_LINK8_MAX_ALPHABET ? 2u : 4u));

    /* Prefixes: the empty key and every key of up to two symbols. */
    char **got = calloc(n, sizeof(*got));
    unsigned mismatches = 0, prefixes = 0;
    for (int64_t pi = -1; pi < (int64_t)n; pi++) {
        const char *prefix = pi < 0 ? "" : keys[pi];
        size_t plen = strlen(prefix);
        size_t psyms = prime_utf8_count(prefix, plen);
        if (psyms > 2)
            continue;
        prefixes++;
        uint32_t node = prime_dict_walk(&d, PRIME_DICT_ROOT, prefix, plen);
        collect_t c = { &d, got, 0, n, true, psyms };
        prime_dict_predict(&d, node, collect_cb, &c);
        /* Expected: the sorted keys that start with prefix. */
        size_t e = 0;
        bool ok = c.depth_ok;
        for (uint32_t i = 0; i < n; i++) {
            if (strncmp(keys[i], prefix, plen) != 0)
                continue;
            ok &= e < c.n && strcmp(got[e], keys[i]) == 0;
            e++;
        }
        ok &= e == c.n;
        mismatches += !ok;
        for (size_t i = 0; i < c.n && i < n; i++)
            free(got[i]);
    }
    CHECK(prefixes > 1 && mismatches == 0);
    free(got);
    for (uint32_t i = 0; i < n; i++)
        free(keys[i]);
    free(keys);
    free(tsv);
    free(data);
}

void test_dict(void)
{
    CHECK(prime_crc32(0, "123456789", 9) == 0xcbf43926u);
    CHECK(prime_crc32(prime_crc32(0, "1234", 4), "56789", 5) == 0xcbf43926u);
    CHECK(prime_crc32(0xabcdef01u, NULL, 0) == 0xabcdef01u);
    size_t size;
    uint8_t *data = build_dict(test_tsv, &size);
    prime_dict_t d;
    uint32_t key;
    char buf[64];

    CHECK(data != NULL);
    if (!data)
        return;
    CHECK(prime_dict_open(&d, data, size, PRIME_DICT_OPEN_VERIFY_CHECKSUM) == PRIME_OK);
    CHECK(d.kind == PRIME_DICT_KIND_TABLE);
    CHECK(d.key_count == 10);
    CHECK(d.entry_count == 13);
    CHECK(d.max_key_len == 4);

    CHECK(prime_dict_lookup(&d, "a", 1, &key));
    CHECK_STR(entry_text(&d, key, 0, buf), "工");
    CHECK_STR(entry_text(&d, key, 1, buf), "戈");
    CHECK(prime_dict_lookup(&d, "b", 1, &key));
    uint32_t first;
    CHECK(prime_dict_key_entries(&d, key, &first) == 2);
    CHECK_STR(entry_text(&d, key, 0, buf), "了");
    CHECK_STR(entry_text(&d, key, 1, buf), "子");
    CHECK(prime_dict_lookup(&d, "abcd", 4, &key));
    CHECK_STR(entry_text(&d, key, 1, buf), "攻");
    CHECK(prime_dict_lookup(&d, "中文", strlen("中文"), &key));
    CHECK_STR(entry_text(&d, key, 0, buf), "汉语");
    CHECK(!prime_dict_lookup(&d, "aaa", 3, &key)); /* inner node, not a key */
    CHECK(!prime_dict_lookup(&d, "c", 1, &key));
    CHECK(!prime_dict_lookup(&d, "", 0, &key));
    CHECK(!prime_dict_lookup(&d, "ax", 2, &key));
    CHECK(prime_dict_label(&d, 'z') == 0);
    CHECK(prime_dict_symbol(&d, prime_dict_label(&d, 0x4e2d)) == 0x4e2d);

    /* Prediction: lexicographic order, depth relative to the start. */
    visit_t v;
    memset(&v, 0, sizeof(v));
    v.d = &d;
    uint32_t node = prime_dict_walk(&d, PRIME_DICT_ROOT, "a", 1);
    CHECK(node != PRIME_DICT_NODE_NONE);
    prime_dict_predict(&d, node, visit_cb, &v);
    CHECK(v.n == 7);
    CHECK_STR(v.keys[0], "a");
    CHECK_STR(v.keys[1], "aa");
    CHECK_STR(v.keys[2], "aaaa");
    CHECK_STR(v.keys[3], "ab");
    CHECK_STR(v.keys[4], "abc");
    CHECK_STR(v.keys[5], "abcd");
    CHECK_STR(v.keys[6], "abce");
    CHECK(v.depth[0] == 0 && v.depth[2] == 3 && v.depth[3] == 1);
    char tiny[3];
    CHECK(prime_dict_node_path(&d, node, tiny, sizeof(tiny)) == 1);
    node = prime_dict_walk(&d, PRIME_DICT_ROOT, "abcd", 4);
    CHECK(prime_dict_node_path(&d, node, tiny, sizeof(tiny)) == 0 && tiny[0] == '\0');

    const char *val;
    size_t vlen;
    CHECK(prime_dict_info(&d, "license", &val, &vlen) && vlen == 7 &&
          memcmp(val, "CC0-1.0", 7) == 0);
    CHECK(!prime_dict_info(&d, "lic", &val, &vlen));

    /* Builder input checks. */
    prime_dictbuild_t *b = prime_dictbuild_new(PRIME_DICT_KIND_TABLE);
    char longkey[PRIME_DICT_MAX_KEY_LEN + 2];
    memset(longkey, 'a', sizeof(longkey) - 1);
    longkey[sizeof(longkey) - 1] = '\0';
    CHECK(prime_dictbuild_add(b, longkey, strlen(longkey), "x", 1, 0) != 0);
    CHECK(prime_dictbuild_add(b, "a", 1, "", 0, 0) != 0);
    CHECK(prime_dictbuild_add(b, "a", 1, "x", 1, 70000) != 0);
    CHECK(prime_dictbuild_add(b, "\xff", 1, "x", 1, 0) != 0);
    CHECK(prime_dictbuild_load(b, "a\tx\n", 4, "t") != 0);
    void *empty;
    size_t esize;
    CHECK(prime_dictbuild_finish(b, &empty, &esize) != 0);
    prime_dictbuild_free(b);

    test_dict_corruption(data, size);
    free(data);

    test_predict_random(20, 2000, 1);    /* 8-bit links */
    test_predict_random(254, 4000, 2);   /* largest alphabet with 8-bit links */
    test_predict_random(410, 6000, 3);   /* 16-bit links (pinyin-sized) */
    test_predict_random(3000, 6000, 4);
}

/* ----------------------------------------------------------- IME core */

static const char test_method_ini[] =
    "[method]\n"
    "id = t\n"
    "name = Test\n"
    "language = zh_CN\n"
    "indicator = T\n"
    "engine = table\n"
    "page_size = 3\n"
    "digit_separators = .\n"
    "[table]\n"
    "max_code_length = 4\n"
    "auto_commit_unique = true\n"
    "page_prev_keys = -\n"
    "page_next_keys = =\n"
    "[punct]\n"
    ", = ，\n"
    ". = 。\n"
    "\" = “ ”\n"
    "U+3B = ；\n";

#define S(lit) lit, strlen(lit)

static int fail_after = -1;

static void *t_alloc(void *u, size_t n)
{
    if (fail_after == 0) {
        fail_after = -1;
        return NULL;
    }
    if (fail_after > 0)
        fail_after--;
    (*(int *)u)++;
    return malloc(n);
}

static void t_free(void *u, void *p)
{
    (*(int *)u)--;
    free(p);
}

static char g_log[256];

static void t_log(void *u, const char *msg)
{
    (void)u;
    snprintf(g_log, sizeof(g_log), "%s", msg);
}

/* In-memory files: methods/t.ini (plus "dictionary = dict/t.dict"),
 * dict/t.dict and methods/bad.ini, whose dictionary does not exist. */
static const char bad_method_ini[] = "[method]\nid = bad\nengine = table\n"
                                     "dictionary = dict/none.dict\n";
static struct {
    const char *path;
    const void *data;
    size_t size;
} g_files[5] = { { "methods/t.ini", NULL, 0 }, { "dict/t.dict", NULL, 0 },
                 { "methods/bad.ini", bad_method_ini, sizeof(bad_method_ini) - 1 } };
static int g_open_files, g_dict_reads;

static prime_status_t t_read(void *u, const char *path, void **data, size_t *size)
{
    (void)u;
    if (!strncmp(path, "dict/", 5))
        g_dict_reads++;
    for (size_t i = 0; i < sizeof(g_files) / sizeof(g_files[0]); i++) {
        if (!g_files[i].path || strcmp(path, g_files[i].path) != 0)
            continue;
        const char *extra = i == 0 ? "[method]\ndictionary = dict/t.dict\n" : "";
        size_t n = g_files[i].size + strlen(extra);
        char *p = malloc(n + 1);
        memcpy(p, g_files[i].data, g_files[i].size);
        memcpy(p + g_files[i].size, extra, strlen(extra));
        *data = p;
        *size = n;
        g_open_files++;
        return PRIME_OK;
    }
    return PRIME_E_NOT_FOUND;
}

static void t_free_file(void *u, void *p)
{
    (void)u;
    g_open_files--;
    free(p);
}

/* A context call's status and result flags in one value for CHECKs. */
#define T_NOMEM 0x10000u
#define T_ERROR 0x20000u

static uint32_t t_res(prime_status_t st, uint32_t r)
{
    return st == PRIME_OK ? r : st == PRIME_E_NOMEM ? T_NOMEM : T_ERROR;
}

static uint32_t t_key(prime_context_t *c, const prime_key_event_t *ev)
{
    uint32_t r;
    prime_status_t st = prime_context_process_key(c, ev, &r);
    return t_res(st, r);
}

static uint32_t t_select(prime_context_t *c, uint32_t index)
{
    uint32_t r;
    prime_status_t st = prime_context_select_candidate(c, index, &r);
    return t_res(st, r);
}

static uint32_t t_highlight(prime_context_t *c, uint32_t index)
{
    uint32_t r;
    prime_status_t st = prime_context_highlight_candidate(c, index, &r);
    return t_res(st, r);
}

static uint32_t t_resize(prime_context_t *c, int delta)
{
    uint32_t r;
    prime_status_t st = prime_context_resize_segment(c, delta, &r);
    return t_res(st, r);
}

static uint32_t t_commit(prime_context_t *c)
{
    uint32_t r;
    prime_status_t st = prime_context_commit(c, &r);
    return t_res(st, r);
}

static uint32_t t_reset(prime_context_t *c)
{
    uint32_t r;
    prime_status_t st = prime_context_reset(c, &r);
    return t_res(st, r);
}

static uint32_t t_enable(prime_context_t *c, bool on)
{
    uint32_t r;
    prime_status_t st = prime_context_set_enabled(c, on, &r);
    return t_res(st, r);
}

/* Take all pending commit text. */
static const char *t_taken(prime_context_t *c)
{
    static char buf[256];
    size_t n = sizeof(buf) - 1;
    if (prime_context_take_commit(c, buf, &n) != PRIME_OK)
        n = 0;
    buf[n] = '\0';
    return buf;
}

/* The next key of a sequence (harness syntax subset), mapped by km. */
static bool next_event(const prime_keymap_t *km, const char *keys, size_t *pos,
                       prime_key_event_t *ev)
{
    size_t len = strlen(keys);
    if (*pos >= len)
        return false;
    memset(ev, 0, sizeof(*ev));
    if (keys[*pos] == '{') {
        const char *close = strchr(keys + *pos, '}');
        prime_key_binding_t b;
        CHECK(close && prime_key_binding_parse(keys + *pos + 1,
                                               (size_t)(close - keys - *pos - 1),
                                               &b) == PRIME_OK);
        if (!close)
            return false;
        *pos = (size_t)(close - keys) + 1;
        ev->key = b.key;
        ev->mods = b.mods;
        ev->code = b.code;
        ev->text = b.key == PRIME_KEY_CHAR ? b.code : b.key == PRIME_KEY_SPACE ? ' ' : 0;
    } else {
        uint32_t cp;
        *pos += prime_utf8_decode(keys + *pos, len - *pos, &cp);
        ev->key = cp == ' ' ? PRIME_KEY_SPACE : PRIME_KEY_CHAR;
        ev->text = cp;
        ev->code = cp >= 'A' && cp <= 'Z' ? cp + 32 : cp;
        ev->mods = cp >= 'A' && cp <= 'Z' ? PRIME_MOD_SHIFT : 0;
    }
    prime_keymap_apply(km, ev);
    return true;
}

/* Type a key sequence (harness syntax subset) into an "editor" string. */
static void type(prime_context_t *ctx, const prime_keymap_t *km, const char *keys, char *out,
                 size_t size)
{
    size_t pos = 0, olen = strlen(out);
    prime_key_event_t ev;

    while (next_event(km, keys, &pos, &ev)) {
        uint32_t r = t_key(ctx, &ev);
        size_t clen;
        const char *c = prime_context_peek_commit(ctx, &clen);
        CHECK(!clen == !(r & PRIME_RESULT_COMMIT));
        if (olen + clen < size) {
            memcpy(out + olen, c, clen);
            olen += clen;
        }
        prime_context_consume_commit(ctx, clen);
        if (!(r & PRIME_RESULT_CONSUMED)) {
            if (ev.text >= 0x20 && olen + 4 < size)
                olen += prime_utf8_encode(ev.text, out + olen);
            else if (ev.key == PRIME_KEY_BACKSPACE && olen)
                olen -= prime_utf8_prev_len(out, olen);
        }
        out[olen] = '\0';
    }
}

/* Fresh output for each sequence; returns the output. */
static const char *run(prime_context_t *ctx, const prime_keymap_t *km, const char *keys)
{
    static char out[256];
    out[0] = '\0';
    prime_context_reset(ctx, NULL);
    t_taken(ctx); /* drop text an earlier direct call left pending */
    type(ctx, km, keys, out, sizeof(out));
    return out;
}

static const char *preedit(prime_context_t *ctx)
{
    static char buf[128];
    size_t n;
    const char *p = prime_context_preedit(ctx, &n);
    memcpy(buf, p, n);
    buf[n] = '\0';
    return buf;
}

/* Candidates of the current page as "text~comment text ..." */
static const char *page(prime_context_t *ctx)
{
    static char buf[256];
    prime_state_t st;
    prime_candidate_t c[9];
    size_t n = 0;
    prime_context_get_state(ctx, &st);
    uint32_t k = prime_context_get_candidates(ctx, st.page_start, c, st.page_size);
    buf[0] = '\0';
    for (uint32_t i = 0; i < k; i++) {
        n += (size_t)snprintf(buf + n, sizeof(buf) - n, "%s%.*s%s%.*s", i ? " " : "",
                              (int)c[i].text_len, c[i].text, c[i].comment_len ? "~" : "",
                              (int)c[i].comment_len, c[i].comment);
    }
    return buf;
}

/* Everything an application can observe about a context, as text. */
static void snapshot(prime_context_t *ctx, char *buf, size_t size)
{
    prime_state_t st;
    size_t n, len;
    prime_context_get_state(ctx, &st);
    n = (size_t)snprintf(buf, size, "on=%d m=%u n=%u hl=%u seg=%u f=%u cur=%u pend=%zu|",
                         st.enabled, st.method, st.candidate_count, st.highlight,
                         st.segment_count, st.focus_segment, st.cursor, st.commit_pending);
    const char *p = prime_context_preedit(ctx, &len);
    n += (size_t)snprintf(buf + n, size - n, "%.*s|", (int)len, p);
    prime_segment_t seg[PRIME_MAX_SEGMENTS];
    uint32_t ns = PRIME_MAX_SEGMENTS;
    CHECK(prime_context_get_segments(ctx, seg, &ns) == PRIME_OK);
    for (uint32_t i = 0; i < ns && n < size; i++)
        n += (size_t)snprintf(buf + n, size - n, "%u+%u/%u ", seg[i].start, seg[i].length,
                              seg[i].status);
    p = prime_context_peek_commit(ctx, &len);
    if (n < size)
        n += (size_t)snprintf(buf + n, size - n, "|%.*s|", (int)len, p);
    prime_candidate_t c[16];
    for (uint32_t first = 0; first < st.candidate_count && n < size; first += 16) {
        uint32_t k = prime_context_get_candidates(ctx, first, c, 16);
        for (uint32_t i = 0; i < k && n < size; i++)
            n += (size_t)snprintf(buf + n, size - n, "%.*s~%.*s ", (int)c[i].text_len,
                                  c[i].text, (int)c[i].comment_len, c[i].comment);
    }
}

/*
 * plan.md §6: a call that fails leaves the context unchanged, and retrying
 * it gives what an undisturbed call gives. For every key of keys, fail each
 * allocation the key makes in turn.
 */
static void check_atomic(prime_engine_t *e, const prime_keymap_t *km, const char *keys)
{
    static char before[16384], after[16384], clean[16384];
    char out[256];
    size_t start = 0, end = 0;
    prime_key_event_t ev;

    while (next_event(km, keys, &end, &ev)) {
        char prefix[256];
        CHECK(start < sizeof(prefix));
        memcpy(prefix, keys, start);
        prefix[start] = '\0';
        for (int k = -1;; k++) {
            prime_context_t *ctx;
            if (prime_context_create(e, &ctx) != PRIME_OK)
                break;
            prime_context_set_enabled(ctx, true, NULL);
            out[0] = '\0';
            type(ctx, km, prefix, out, sizeof(out));
            snapshot(ctx, before, sizeof(before));
            fail_after = k;
            uint32_t r = t_key(ctx, &ev);
            bool reached = k >= 0 && fail_after == -1;
            fail_after = -1;
            if (k < 0) {
                snapshot(ctx, clean, sizeof(clean)); /* undisturbed */
            } else if (r == T_NOMEM) {
                snapshot(ctx, after, sizeof(after));
                CHECK_STR(after, before);
                CHECK(t_key(ctx, &ev) != T_NOMEM);
                snapshot(ctx, after, sizeof(after));
                CHECK_STR(after, clean);
            } else {
                /* A failure the call recovered from must not show. */
                CHECK(r != T_ERROR);
                snapshot(ctx, after, sizeof(after));
                CHECK_STR(after, clean);
            }
            prime_context_destroy(ctx);
            if (k >= 0 && !reached)
                break; /* the key made fewer than k + 1 allocations */
        }
        start = end;
    }
}

static uint32_t profile_tick(void)
{
    static uint32_t ticks = UINT32_MAX - 2;
    return ticks++;
}

void test_ime(void)
{
    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, NULL, NULL, t_log };
    prime_engine_t *e;
    prime_context_t *ctx;
    prime_keymap_t km;
    size_t dsize;
    void *dict = build_dict(test_tsv, &dsize);

    prime_keymap_load_default(&km, "sdl");
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_add_method(e, test_method_ini, strlen(test_method_ini), dict, dsize) ==
          PRIME_OK);
    /* Same id twice, unknown engine, missing dictionary. */
    CHECK(prime_engine_add_method(e, test_method_ini, strlen(test_method_ini), dict, dsize) ==
          PRIME_E_INVALID);
    CHECK(prime_engine_add_method(e, S("[method]\nid=x\nengine=nope\n"), dict, dsize) ==
          PRIME_E_UNSUPPORTED);
    CHECK(prime_engine_add_method(e, S("[method]\nid=y\nengine=table\n"), NULL, 0) ==
          PRIME_E_NOT_FOUND);
    CHECK(prime_engine_add_method(e, S("[method]\nid=bad id\nengine=table\n"), dict, dsize) ==
          PRIME_E_FORMAT);
    CHECK(prime_engine_load_method(e, "t") == PRIME_E_UNSUPPORTED); /* no read_file */
    CHECK(prime_engine_method_count(e) == 1);
    prime_method_info_t info;
    CHECK(prime_engine_method_info(e, 0, &info) == PRIME_OK);
    CHECK_STR(info.id, "t");
    CHECK_STR(info.name, "Test");
    CHECK_STR(info.engine, "table");
    CHECK_STR(info.indicator, "T");
    CHECK(prime_engine_find_method(e, "t") == 0);
    CHECK(prime_engine_find_method(e, "u") == PRIME_METHOD_NONE);

    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_state_t st;
    prime_context_get_state(ctx, &st);
    CHECK(!st.enabled && st.method == 0 && !st.composing);

    /* Off: everything passes through. */
    prime_key_event_t punct = { .action = PRIME_ACTION_PUNCT_TOGGLE };
    CHECK(st.has_punct && !st.ascii_punct);
    CHECK(t_key(ctx, &punct) == 0);
    CHECK_STR(run(ctx, &km, "ab,"), "ab,");
    CHECK(t_enable(ctx, true) == PRIME_RESULT_STATE);

    /* Exact candidates first, then completions by cost with the rest of the
     * code as a hint; duplicates of exact matches are dropped. */
    CHECK_STR(run(ctx, &km, "a"), "");
    CHECK_STR(preedit(ctx), "a");
    CHECK_STR(page(ctx), "工 戈 式~a");
    prime_context_get_state(ctx, &st);
    CHECK(st.composing && st.candidate_count == 8 && st.page_size == 3 && st.page_start == 0);
    prime_segment_t seg;
    uint32_t nseg = 0;
    CHECK(prime_context_get_segments(ctx, &seg, &nseg) == PRIME_E_BUFFER_TOO_SMALL && nseg == 1);
    nseg = 1;
    CHECK(prime_context_get_segments(ctx, &seg, &nseg) == PRIME_OK && nseg == 1);
    CHECK(seg.start == 0 && seg.length == 1 && seg.status == PRIME_SEGMENT_INPUT);

    CHECK_STR(run(ctx, &km, "a "), "工");
    CHECK_STR(run(ctx, &km, "a2"), "戈");
    /* A host can put two candidates on page one and four on page two.
     * The host's boundaries apply only to the key that supplied them. */
    CHECK_STR(run(ctx, &km, "a"), "");
    prime_candidate_page_t layout = {0, 0, 2};
    prime_key_event_t event = { .action = PRIME_ACTION_PAGE_NEXT };
    uint32_t result;
    CHECK(prime_context_process_key_paged(ctx, &event, &layout, &result) == PRIME_OK);
    prime_context_get_state(ctx, &st);
    CHECK(st.highlight == 2 && st.page_size == 3);
    CHECK(prime_context_process_key_paged(ctx, &event, &layout, &result) == PRIME_E_INVALID);
    CHECK(!result);
    layout.start = 2;
    layout.end = 6;
    event.action = PRIME_ACTION_SELECT_4;
    CHECK(prime_context_process_key_paged(ctx, &event, &layout, &result) == PRIME_OK);
    CHECK(result & PRIME_RESULT_COMMIT);
    size_t pending;
    const char *picked = prime_context_peek_commit(ctx, &pending);
    CHECK(pending == strlen("功") && !memcmp(picked, "功", pending));
    prime_context_consume_commit(ctx, pending);
    CHECK_STR(run(ctx, &km, "a{Down} "), "戈");
    CHECK_STR(run(ctx, &km, "a{Down}{Down}{Up} "), "戈");
    CHECK_STR(run(ctx, &km, "a="), "");
    CHECK_STR(page(ctx), "节~b 基~bc 功~bcd");
    CHECK_STR(run(ctx, &km, "a=3"), "功");
    CHECK_STR(run(ctx, &km, "a{PageDown}{PageDown}"), "");
    CHECK_STR(page(ctx), "攻~bcd 劝~bce");
    CHECK_STR(run(ctx, &km, "a{PageDown}{PageDown}{PageDown}-1"), "节");
    CHECK_STR(run(ctx, &km, "a{PageDown}{PageDown}9"), ""); /* no 9th: ignored */
    CHECK_STR(preedit(ctx), "a");

    /* Unique full-length code commits itself; overflow commits first. */
    CHECK_STR(run(ctx, &km, "aaaa"), "工");
    CHECK_STR(run(ctx, &km, "abce"), "劝");
    CHECK_STR(run(ctx, &km, "abcd"), "");
    CHECK_STR(page(ctx), "功 攻");
    CHECK_STR(run(ctx, &km, "abcdb"), "功");
    CHECK_STR(preedit(ctx), "b");
    CHECK_STR(run(ctx, &km, "abcdb "), "功了");

    /* Enter commits the code, Esc discards, Backspace edits. */
    CHECK_STR(run(ctx, &km, "ab{Enter}"), "ab");
    CHECK_STR(run(ctx, &km, "ab{Esc}"), "");
    CHECK_STR(preedit(ctx), "");
    CHECK_STR(run(ctx, &km, "abc{Backspace}"), "");
    CHECK_STR(preedit(ctx), "ab");
    CHECK_STR(run(ctx, &km, "a{Backspace}{Backspace}"), "");
    CHECK_STR(run(ctx, &km, "x{Backspace}"), "");

    /* Empty code: Space clears it. */
    CHECK_STR(run(ctx, &km, "aab"), "");
    CHECK_STR(page(ctx), "");
    CHECK_STR(run(ctx, &km, "aab "), "");
    CHECK_STR(preedit(ctx), "");

    /* Punctuation, paired quotes, digit separators, other characters. */
    CHECK_STR(run(ctx, &km, ","), "，");
    CHECK_STR(run(ctx, &km, "a,"), "工，");
    CHECK_STR(run(ctx, &km, "\"a\""), "“工”");
    CHECK_STR(run(ctx, &km, ";"), "；");
    CHECK_STR(run(ctx, &km, "3.14"), "3.14");
    CHECK_STR(run(ctx, &km, "a."), "工。");
    CHECK_STR(run(ctx, &km, "aA"), "工A");
    CHECK_STR(run(ctx, &km, "A1 "), "A1 ");
    CHECK_STR(run(ctx, &km, "aab,"), "aab，"); /* empty code: raw input */

    /* Toggle without losing the selection, even if the key repeats. */
    CHECK_STR(run(ctx, &km, "a{Down}"), "");
    CHECK(t_key(ctx, &punct) == (PRIME_RESULT_CONSUMED | PRIME_RESULT_STATE));
    punct.flags = PRIME_KEYF_REPEAT;
    CHECK(t_key(ctx, &punct) == PRIME_RESULT_CONSUMED);
    punct.flags = 0;
    prime_context_get_state(ctx, &st);
    CHECK(st.ascii_punct && st.composing && st.highlight == 1 && !st.commit_pending);
    CHECK_STR(preedit(ctx), "a");
    CHECK_STR(run(ctx, &km, "a,"), "工,");
    CHECK(prime_context_set_method(ctx, 0) == PRIME_OK);
    CHECK_STR(run(ctx, &km, "{F12}{F12}a."), "工.");
    uint32_t mode_result;
    CHECK(prime_context_set_ascii_punct(ctx, true, &mode_result) == PRIME_OK && !mode_result);
    CHECK(prime_context_set_ascii_punct(ctx, false, &mode_result) == PRIME_OK &&
          mode_result == PRIME_RESULT_STATE);

    /* IME toggle: off commits the raw input; method_next turns it on. */
    CHECK_STR(run(ctx, &km, "ab{F12}c"), "abc");
    prime_context_get_state(ctx, &st);
    CHECK(!st.enabled);
    CHECK_STR(run(ctx, &km, "{F11}a "), "工");
    CHECK_STR(run(ctx, &km, "{F12}{F12}a "), "工");

    /* Direct API. */
    run(ctx, &km, "a");
    CHECK(t_highlight(ctx, 4) == PRIME_RESULT_UPDATE);
    CHECK(t_highlight(ctx, 99) == T_ERROR);
    prime_context_get_state(ctx, &st);
    CHECK(st.highlight == 4 && st.page_start == 3);
    CHECK(t_select(ctx, 1) & PRIME_RESULT_COMMIT);
    CHECK(t_select(ctx, 0) == T_ERROR); /* nothing composed */
    /* Commit text accumulates across calls (a modifier key, a method switch,
     * more typing) until it is taken, exactly once. */
    prime_key_event_t shift = { .key = PRIME_KEY_MODIFIER, .mods = PRIME_MOD_SHIFT };
    prime_key_event_t ka = { .key = PRIME_KEY_CHAR, .code = 'a', .text = 'a' };
    prime_key_event_t kb = { .key = PRIME_KEY_CHAR, .code = 'b', .text = 'b' };
    prime_keymap_apply(&km, &ka);
    prime_keymap_apply(&km, &kb);
    prime_context_get_state(ctx, &st);
    CHECK(st.commit_pending == strlen("戈"));
    CHECK(t_key(ctx, &shift) == 0);
    CHECK(prime_context_set_method(ctx, 0) == PRIME_OK);
    CHECK(t_key(ctx, &ka) & PRIME_RESULT_CONSUMED);
    CHECK(t_key(ctx, &kb) & PRIME_RESULT_CONSUMED);
    CHECK(t_commit(ctx) == (PRIME_RESULT_CONSUMED | PRIME_RESULT_COMMIT | PRIME_RESULT_UPDATE));
    char small[4];
    size_t clen = sizeof(small);
    CHECK(prime_context_take_commit(ctx, small, &clen) == PRIME_E_BUFFER_TOO_SMALL);
    CHECK(clen == strlen("戈ab"));
    CHECK_STR(t_taken(ctx), "戈ab");
    CHECK_STR(t_taken(ctx), "");
    clen = 0;
    CHECK(prime_context_take_commit(ctx, NULL, &clen) == PRIME_OK && clen == 0);
    /* Peek and consume part of it. */
    run(ctx, &km, "ab");
    CHECK(t_commit(ctx) & PRIME_RESULT_COMMIT);
    const char *ct = prime_context_peek_commit(ctx, &clen);
    CHECK(clen == 2 && memcmp(ct, "ab", 2) == 0);
    prime_context_consume_commit(ctx, 1);
    CHECK_STR(t_taken(ctx), "b");
    run(ctx, &km, "ab");
    CHECK(t_resize(ctx, 1) == 0);
    CHECK(t_reset(ctx) == PRIME_RESULT_UPDATE);
    CHECK_STR(preedit(ctx), "");
    CHECK(prime_context_set_method(ctx, 5) == PRIME_E_NOT_FOUND);

    /* Ctrl chords pass through when idle. */
    prime_key_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.key = PRIME_KEY_CHAR;
    ev.code = 'c';
    ev.text = 'c';
    ev.mods = PRIME_MOD_CTRL;
    prime_keymap_apply(&km, &ev);
    CHECK(t_key(ctx, &ev) == 0);

    /* A failed call changes nothing; its retry matches an undisturbed call. */
    check_atomic(e, &km, "abcdb ");
    check_atomic(e, &km, "a=3");
    check_atomic(e, &km, "\"a,\"");
    check_atomic(e, &km, "ab{Enter}");
    check_atomic(e, &km, "ab{F12}");

    CHECK(prime_engine_destroy(e) == PRIME_E_BUSY);
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0);

    /* prime.ini [ime] through a host that serves files. */
    g_files[0].data = test_method_ini;
    g_files[0].size = strlen(test_method_ini);
    g_files[1].data = dict;
    g_files[1].size = dsize;
    host.read_file = t_read;
    host.free_file = t_free_file;
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    const char *cfg = "[ime]\nmethods = t, missing, t\nenabled = yes\n"
                      "ascii_punct = true\nverify_checksum = no\n";
    CHECK(prime_engine_load_config(e, S(cfg)) == PRIME_E_NOT_FOUND);
    CHECK(prime_engine_method_count(e) == 1); /* "missing" fails, second "t" too */
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_get_state(ctx, &st);
    CHECK(st.enabled && st.ascii_punct);
    CHECK_STR(run(ctx, &km, "b,"), "了,");
    CHECK(t_key(ctx, &punct) & PRIME_RESULT_STATE);
    CHECK_STR(run(ctx, &km, "b,"), "了，");
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0 && g_open_files == 0);

    /* Dictionaries open on first use; a method that cannot open is skipped. */
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    g_dict_reads = 0;
    cfg = "[ime]\nmethods = bad, t\nenabled = yes\n";
    CHECK(prime_engine_load_config(e, S(cfg)) == PRIME_OK);
    CHECK(prime_engine_method_count(e) == 2);
    CHECK(g_dict_reads == 0);
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    CHECK(g_dict_reads == 2); /* bad (missing), then t */
    prime_context_get_state(ctx, &st);
    CHECK(st.method == 1);
    CHECK(prime_context_set_method(ctx, 0) == PRIME_E_NOT_FOUND);
    CHECK(prime_engine_open_method(e, 0) == PRIME_E_NOT_FOUND);
    CHECK(g_dict_reads == 2); /* not retried */
    prime_key_event_t next = { .action = PRIME_ACTION_METHOD_NEXT };
    CHECK(t_key(ctx, &next) & PRIME_RESULT_CONSUMED);
    prime_context_get_state(ctx, &st);
    CHECK(st.method == 1);
    CHECK_STR(run(ctx, &km, "b "), "了");
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0 && g_open_files == 0);

    /* [preedit] shows input keys as radicals, also in completion hints. */
    host.read_file = NULL;
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=cj\nengine=table\n"
                                       "[table]\ncompletion = true\n"
                                       "[preedit]\na = 日\nb = 月\nc = 金\nU+3B = ；\n"),
                                  dict, dsize) == PRIME_OK);
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_set_enabled(ctx, true, NULL);
    CHECK_STR(run(ctx, &km, "ab"), "");
    CHECK_STR(preedit(ctx), "日月");
    CHECK(t_key(ctx, &punct) == 0);
    prime_context_get_state(ctx, &st);
    CHECK(!st.has_punct && !st.ascii_punct && st.composing);
    CHECK(strstr(page(ctx), "基~金") != NULL);
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    host.read_file = t_read;

    /* extended_charset = false hides CJK Extension B (and A, compatibility). */
    {
        /* U+20000, U+3400 and the compatibility ideograph U+F900. */
        const char *ext_tsv = "a\t\xf0\xa0\x80\x80\t1\na\t工\t2\na\t\xe3\x90\x80\t3\n"
                              "ab\t\xef\xa4\x80\t4\nab\t节\t5\n";
        size_t esize;
        void *edict = build_dict(ext_tsv, &esize);
        CHECK(prime_engine_create(&host, &e) == PRIME_OK);
        CHECK(prime_engine_add_method(e, S("[method]\nid=ex\nengine=table\n"
                                           "[table]\nextended_charset = false\n"),
                                      edict, esize) == PRIME_OK);
        CHECK(prime_context_create(e, &ctx) == PRIME_OK);
        prime_context_set_enabled(ctx, true, NULL);
        run(ctx, &km, "a");
        CHECK_STR(page(ctx), "工 节~b");
        prime_context_destroy(ctx);
        CHECK(prime_engine_destroy(e) == PRIME_OK);
        free(edict);
    }

    /* CRC, validation and initialization are disjoint even across timer wrap. */
    prime_method_profile_t profile = { profile_tick };
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_load_method(e, "t") == PRIME_OK);
    CHECK(prime_engine_open_method_profiled(e, 0, &profile) == PRIME_OK);
    CHECK(profile.crc_checked && profile.crc_ms == 1 && profile.validate_ms == 2 &&
          profile.init_ms == 1);
    CHECK(prime_engine_open_method_profiled(e, 0, &profile) == PRIME_OK);
    CHECK(!profile.crc_checked && !profile.crc_ms && !profile.validate_ms && !profile.init_ms);
    CHECK(prime_engine_destroy(e) == PRIME_OK);

    /* The same metadata rules apply to staged files and setup preflight. */
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    const char mismatch[] = "[method]\nid=another\nengine=table\n";
    g_files[0].data = mismatch;
    g_files[0].size = sizeof(mismatch) - 1;
    CHECK(prime_engine_load_method(e, "t") == PRIME_E_FORMAT);
    const char fallback[] = "[method]\nid=t\nname=\xff\nengine=table\n";
    g_files[0].data = fallback;
    g_files[0].size = sizeof(fallback) - 1;
    CHECK(prime_engine_load_method(e, "t") == PRIME_OK);
    CHECK(prime_engine_method_info(e, 0, &info) == PRIME_OK);
    CHECK_STR(info.name, "t");
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    g_files[0].data = test_method_ini;
    g_files[0].size = sizeof(test_method_ini) - 1;

    /* An unopened method is released without its engine finalizer. */
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_load_method(e, "t") == PRIME_OK);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0 && g_open_files == 0);
    free(dict);
}

/* ------------------------------------------------------ phonetic engine */

/* Costs chosen so that every expectation below follows from the sums. */
static const char test_py_tsv[] =
    "#! name = py\n"
    "#~ lue\tlve\n"
    "zhong\t中\t1000\n"
    "zhong\t种\t1500\n"
    "guo\t国\t1200\n"
    "guo\t过\t1100\n"
    "zhong guo\t中国\t1500\n"
    "ren\t人\t900\n"
    "zhong guo ren\t中国人\t2000\n"
    "xi\t西\t1300\n"
    "an\t安\t1300\n"
    "xian\t先\t1200\n"
    "xi an\t西安\t2000\n"
    "lve\t略\t1500\n"
    "ni\t你\t800\n"
    "hao\t好\t900\n"
    "ni hao\t你好\t1200\n"
    "a\t啊\t1000\n"
    "o\t哦\t1500\n"
    "nian\t年\t900\n";

static const char test_py_ini[] =
    "[method]\n"
    "id = py\n"
    "engine = phonetic\n"
    "page_size = 3\n"
    "[phonetic]\n"
    "abbreviation_initials = zh, ch, sh\n"
    "[punct]\n"
    ", = ，\n";

static void *build_phonetic(const char *src, size_t *size, prime_dictbuild_t **keep)
{
    prime_dictbuild_t *b = prime_dictbuild_new(PRIME_DICT_KIND_PHONETIC);
    void *data = NULL;
    *size = 0;
    if (prime_dictbuild_load(b, src, strlen(src), "py") == 0)
        prime_dictbuild_finish(b, &data, size);
    if (keep)
        *keep = b;
    else
        prime_dictbuild_free(b);
    return data;
}

/* The SYLL section of a dictionary in a writable buffer. */
static char *syll_section(uint8_t *data, uint32_t *size)
{
    const prime_dict_header_t *h = (const prime_dict_header_t *)data;
    prime_dict_section_t *s = (prime_dict_section_t *)(data + h->section_offset);
    for (uint32_t i = 0; i < h->section_count; i++) {
        if (s[i].id == PRIME_DICT_SEC_SYLL) {
            *size = s[i].size;
            return (char *)data + s[i].offset;
        }
    }
    return NULL;
}

static void test_phonetic_dict(void)
{
    size_t size;
    prime_dictbuild_t *b;
    uint8_t *data = build_phonetic(test_py_tsv, &size, &b);
    prime_dict_t d;
    char key[64];
    uint32_t k, first;

    CHECK(data != NULL);
    if (!data)
        return;
    prime_dictbuild_stats_t st;
    prime_dictbuild_get_stats(b, &st);
    prime_dictbuild_free(b);
    CHECK(st.syllables == 12 && st.alphabet == 12);
    CHECK(prime_dict_open(&d, data, size, PRIME_DICT_OPEN_VERIFY_CHECKSUM) == PRIME_OK);
    CHECK(d.kind == PRIME_DICT_KIND_PHONETIC && d.max_key_len == 3);

    /* Syllables in spelling order, aliases on their syllable's line. */
    const char *line;
    size_t len;
    CHECK(prime_dict_syllable(&d, 1, &line, &len) && len == 1 && memcmp(line, "a", 1) == 0);
    CHECK(prime_dict_syllable(&d, 5, &line, &len) && len == 7 &&
          memcmp(line, "lve lue", 7) == 0);
    CHECK(prime_dict_syllable(&d, 12, &line, &len) && len == 5 &&
          memcmp(line, "zhong", 5) == 0);
    CHECK(!prime_dict_syllable(&d, 0, &line, &len) && !prime_dict_syllable(&d, 13, &line, &len));

    size_t kl = prime_dictbuild_phonetic_key(d.syllables, d.syllables_size, "zhong guo", key,
                                             sizeof(key));
    CHECK(kl == 6);
    CHECK(prime_dict_lookup(&d, key, kl, &k) && prime_dict_key_entries(&d, k, &first) == 1);
    CHECK(prime_dictbuild_phonetic_key(d.syllables, d.syllables_size, "zhong gou", key,
                                       sizeof(key)) == 0);
    CHECK(prime_dictbuild_phonetic_key(d.syllables, d.syllables_size, "lue", key,
                                       sizeof(key)) == 0); /* aliases are not keys */

    /* Children of the root, in label order: every syllable starts a key. */
    prime_dict_iter_t it;
    uint32_t label, child, n = 0, last = 0;
    bool ordered = true;
    prime_dict_iter_init(&d, &it, PRIME_DICT_ROOT);
    while (prime_dict_iter_next(&d, &it, &label, &child)) {
        ordered = ordered && label > last &&
                  child == prime_dict_step_label(&d, PRIME_DICT_ROOT, label);
        last = label;
        n++;
    }
    CHECK(n == 12 && ordered);
    /* zhong -> guo is its only child; the terminal (label 0) is not listed. */
    uint32_t zhong = prime_dict_step_label(&d, PRIME_DICT_ROOT, 12);
    prime_dict_iter_init(&d, &it, zhong);
    CHECK(prime_dict_iter_next(&d, &it, &label, &child) && label == 3);
    CHECK(!prime_dict_iter_next(&d, &it, &label, &child));
    CHECK(prime_dict_step_label(&d, PRIME_DICT_ROOT, 0) == PRIME_DICT_NODE_NONE);
    CHECK(prime_dict_step_label(&d, PRIME_DICT_ROOT, 13) == PRIME_DICT_NODE_NONE);

    /* A table dictionary has no syllables. */
    size_t tsize;
    void *tdata = build_dict(test_tsv, &tsize);
    prime_dict_t td;
    CHECK(prime_dict_open(&td, tdata, tsize, 0) == PRIME_OK && td.syllables == NULL);
    free(tdata);

    /* Builder errors. */
    b = prime_dictbuild_new(PRIME_DICT_KIND_PHONETIC);
    CHECK(prime_dictbuild_add(b, S("zhong  guo"), S("x"), 1) != 0);
    CHECK(prime_dictbuild_add(b, S("zhong guo "), S("x"), 1) != 0);
    CHECK(prime_dictbuild_add(b, S("zh'ong"), S("x"), 1) != 0);
    CHECK(prime_dictbuild_add(b, S("abcdefghijklmnop"), S("x"), 1) != 0);
    CHECK(prime_dictbuild_alias(b, "a b", "a") != 0);
    void *out = NULL;
    size_t osize;
    CHECK(prime_dictbuild_load(b, S("a\tx\t1\n#~ b\ta\n#~ c\tq\n"), "t") == 0);
    CHECK(prime_dictbuild_finish(b, &out, &osize) != 0); /* alias of unknown syllable */
    prime_dictbuild_free(b);
    b = prime_dictbuild_new(PRIME_DICT_KIND_PHONETIC);
    CHECK(prime_dictbuild_load(b, S("a\tx\t1\nb\ty\t1\n#~ b\ta\n"), "t") == 0);
    CHECK(prime_dictbuild_finish(b, &out, &osize) != 0); /* alias is a syllable */
    prime_dictbuild_free(b);
    b = prime_dictbuild_new(PRIME_DICT_KIND_TABLE);
    CHECK(prime_dictbuild_load(b, S("a\tx\t1\n#~ b\ta\n"), "t") == 0);
    CHECK(prime_dictbuild_finish(b, &out, &osize) != 0); /* aliases need syllables */
    prime_dictbuild_free(b);

    /* SYLL damage that the checksum would catch is also caught without it. */
    uint8_t *buf = malloc(size);
    uint32_t ssize;
    memcpy(buf, data, size);
    char *syll = syll_section(buf, &ssize);
    CHECK(syll && ssize > 4 && memcmp(syll, "a\nan\n", 5) == 0);
    syll[0] = 'b'; /* "b" > "an": not ascending */
    CHECK(prime_dict_open(&d, buf, size, 0) == PRIME_E_FORMAT);
    syll[0] = '\''; /* not a spelling character */
    CHECK(prime_dict_open(&d, buf, size, 0) == PRIME_E_FORMAT);
    syll[0] = 'a';
    syll[1] = ' '; /* "a an": one line fewer than symbols */
    CHECK(prime_dict_open(&d, buf, size, 0) == PRIME_E_FORMAT);
    memcpy(buf, data, size);
    syll[ssize - 1] = 'x'; /* missing final newline */
    CHECK(prime_dict_open(&d, buf, size, 0) == PRIME_E_FORMAT);
    memcpy(buf, data, size);
    prime_dict_header_t *h = (prime_dict_header_t *)buf;
    prime_dict_section_t *sec = (prime_dict_section_t *)(buf + h->section_offset);
    for (uint32_t i = 0; i < h->section_count; i++) {
        if (sec[i].id == PRIME_DICT_SEC_SYLL)
            sec[i].id = PRIME_DICT_FOURCC('X', 'Y', 'L', 'L'); /* phonetic without SYLL */
    }
    CHECK(prime_dict_open(&d, buf, size, 0) == PRIME_E_FORMAT);
    free(buf);
    free(data);
}

/* Random damage: the engine must load or reject the dictionary, and never
 * read out of bounds or loop while typing. */
static void test_phonetic_corruption(void)
{
    size_t size;
    uint8_t *good = build_phonetic(test_py_tsv, &size, NULL);
    uint8_t *buf = malloc(size);
    prime_keymap_t km;
    unsigned seed = 7, loaded = 0;
    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, NULL, NULL, NULL };

    prime_keymap_load_default(&km, "sdl");
    for (int round = 0; round < 1500; round++) {
        memcpy(buf, good, size);
        for (int i = 0; i < 1 + round % 3; i++) {
            seed = seed * 1103515245u + 12345u;
            size_t pos = (seed >> 8) % size;
            seed = seed * 1103515245u + 12345u;
            buf[pos] ^= (uint8_t)(1u << ((seed >> 16) % 8));
        }
        prime_engine_t *e;
        prime_context_t *ctx;
        CHECK(prime_engine_create(&host, &e) == PRIME_OK);
        const char *cfg = "[ime]\nverify_checksum = no\nenabled = yes\n";
        prime_engine_load_config(e, S(cfg));
        if (prime_engine_add_method(e, S(test_py_ini), buf, size) == PRIME_OK) {
            loaded++;
            CHECK(prime_context_create(e, &ctx) == PRIME_OK);
            run(ctx, &km, "zhongguoren2{Backspace}xi'an zgnii{Enter}");
            prime_context_destroy(ctx);
        }
        CHECK(prime_engine_destroy(e) == PRIME_OK);
    }
    CHECK(loaded > 0 && allocs == 0);
    free(buf);
    free(good);
}

void test_japanese(void)
{
    /* The cheapest first token A loses because its right POS connects
     * poorly to Y. X has two POS variants with the same surface. */
    const char *tsv = "#! unknown_pos=1\n"
                      "あ\tA\t1\t1\t1\nあ\tX\t3\t1\t1\nあ\tX\t5\t1\t2\n"
                      "い\tY\t0\t2\t1\nあい\tZ\t7\t1\t1\n";
    uint16_t penalties[6] = {0}, matrix[9] = {0};
    uint8_t bits[3] = {7, 7, 7};
    matrix[1*3+2] = 100;
    const char *roma = "a\tあ\ni\tい\n", *half = "ア\tｱ\n";
    const char *ini = "[method]\nid=testjp\nengine=japanese\n";
    prime_dictbuild_t *b = prime_dictbuild_new(PRIME_DICT_KIND_JAPANESE);
    prime_dictbuild_grammar(b, 0, penalties, sizeof(penalties));
    prime_dictbuild_grammar(b, 1, matrix, sizeof(matrix));
    prime_dictbuild_grammar(b, 2, bits, sizeof(bits));
    prime_dictbuild_grammar(b, 3, S(roma));
    prime_dictbuild_grammar(b, 4, S(half));
    CHECK(prime_dictbuild_load(b, S(tsv), "testjp") == 0);
    void *data = NULL;
    size_t size;
    CHECK(prime_dictbuild_finish(b, &data, &size) == 0);
    prime_dictbuild_free(b);
    if (!data)
        return;
    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, NULL, NULL, NULL };
    prime_engine_t *engine;
    prime_keymap_t km;
    prime_keymap_load_default(&km, "sdl");
    CHECK(prime_engine_create(&host, &engine) == PRIME_OK);
    CHECK(prime_engine_add_method(engine, S(ini), data, size) == PRIME_OK);
    prime_key_event_t convert = {.action = PRIME_ACTION_CONVERT};
    unsigned failures = 0;
    for (int at = 0; at < 32; ++at) {
        prime_context_t *ctx;
        CHECK(prime_context_create(engine, &ctx) == PRIME_OK);
        prime_context_set_enabled(ctx, true, NULL);
        run(ctx, &km, "ai");
        fail_after = at;
        uint32_t r = t_key(ctx, &convert);
        fail_after = -1;
        if (r == T_NOMEM) {
            ++failures;
            CHECK_STR(preedit(ctx), "あい");
            r = t_key(ctx, &convert);
        }
        CHECK((r & PRIME_RESULT_UPDATE) != 0);
        CHECK_STR(preedit(ctx), "XY");
        prime_reading_range_t ranges[2];
        uint32_t nr = 2;
        CHECK(prime_context_get_reading_ranges(ctx, ranges, &nr) == PRIME_OK && nr == 2);
        CHECK(ranges[0].begin == 0 && ranges[0].end == 1 && ranges[1].end == 2);
        CHECK(t_resize(ctx, INT32_MAX) == PRIME_RESULT_CONSUMED);
        CHECK(t_resize(ctx, 1) & PRIME_RESULT_UPDATE);
        nr = 2;
        CHECK(prime_context_get_reading_ranges(ctx, ranges, &nr) == PRIME_OK && nr == 1);
        /* Every POS pair is a boundary, so XY cannot form one segment. */
        CHECK_STR(preedit(ctx), "Z");
        prime_candidate_t cands[8];
        uint32_t ncands = prime_context_get_candidates(ctx, 0, cands, 8);
        for (uint32_t i = 0; i < ncands; ++i)
            CHECK(!(cands[i].text_len == 2 && !memcmp(cands[i].text, "XY", 2)));
        CHECK(ncands == 2); /* Z, あい */
        CHECK(t_resize(ctx, -1) & PRIME_RESULT_UPDATE);
        CHECK_STR(preedit(ctx), "XY");
        prime_context_destroy(ctx);
    }
    CHECK(failures > 0);

    /* A failed call changes nothing; its retry matches an undisturbed call. */
    check_atomic(engine, &km, "ai{Space}{Shift+Right}{Shift+Left}{Space}{Enter}");
    check_atomic(engine, &km, "ai{Space}{Right}2a{F7}{Enter}");
    check_atomic(engine, &km, "ai{F8}{Esc}{Backspace}i{Enter}");

    /* Editor keys must not reach the application while composing. */
    static const prime_key_t editor_keys[] = {PRIME_KEY_DELETE, PRIME_KEY_HOME, PRIME_KEY_TAB,
                                              PRIME_KEY_LEFT};
    for (int converted = 0; converted < 2; ++converted) {
        prime_context_t *ctx;
        CHECK(prime_context_create(engine, &ctx) == PRIME_OK);
        prime_context_set_enabled(ctx, true, NULL);
        run(ctx, &km, "ai");
        if (converted)
            prime_context_process_key(ctx, &convert, NULL);
        const char *before = converted ? "XY" : "あい";
        for (size_t i = 0; i < sizeof(editor_keys) / sizeof(*editor_keys); ++i) {
            prime_key_event_t ev = {.key = editor_keys[i]};
            prime_keymap_apply(&km, &ev);
            if (converted && ev.action == PRIME_ACTION_SEGMENT_PREV)
                continue; /* handled: moves the focus */
            CHECK(t_key(ctx, &ev) & PRIME_RESULT_CONSUMED);
            CHECK_STR(preedit(ctx), before);
        }
        prime_context_destroy(ctx);
    }
    CHECK(prime_engine_destroy(engine) == PRIME_OK);
    test_dict_corruption(data, size);
    prime_dict_header_t *h = data;
    prime_dict_section_t *sec = (prime_dict_section_t *)((char *)data + h->section_offset);
    prime_dict_t d;
    for (unsigned i = 0; i < h->section_count; ++i) {
        if (sec[i].id == PRIME_DICT_SEC_ENTR) {
            prime_dict_pos_t *pos = (prime_dict_pos_t *)((char *)data + sec[i].offset +
                                                         sizeof(prime_dict_entry_t));
            uint16_t saved = pos->rid;
            pos->rid = 3;
            CHECK(prime_dict_open(&d, data, size, 0) == PRIME_E_FORMAT);
            pos->rid = saved;
        }
        if (sec[i].id == PRIME_DICT_SEC_CONN || sec[i].id == PRIME_DICT_SEC_BNDY ||
            sec[i].id == PRIME_DICT_SEC_PCST) {
            --sec[i].size;
            CHECK(prime_dict_open(&d, data, size, 0) == PRIME_E_FORMAT);
            ++sec[i].size;
        }
    }
    CHECK(allocs == 0);
    free(data);
}

static void test_mixed(void)
{
    static const char mix[] = "[method]\nid=mix\nengine=mixed\ndictionary=dict/py.dict\n"
                              "table_dictionary=dict/t.dict\n[mixed]\nshow_source=true\n"
                              "table_label=码表\nphonetic_label=拼音\nuser_label=已学\n"
                              "show_wubi=true\nsmart_overflow=true\n";
    static const char codes[] = "a\t工\t1\nni\t悄\t1\nni\t你\t2\nnix\t补\t3\n"
                                "xian\t西\t1\nlue\t形\t4\nwq\t你\t1\nw\t你\t2\n"
                                "wqvb\t你好\t1\nggll\t一\t1\n";
    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, t_read, t_free_file, t_log };
    prime_engine_t *e;
    prime_context_t *ctx;
    prime_keymap_t km;
    prime_keymap_load_default(&km, "sdl");
    void *table = build_dict(codes, &g_files[1].size);
    g_files[1].data = table;
    g_files[3].path = "dict/py.dict";
    void *py = build_phonetic(test_py_tsv, &g_files[3].size, NULL);
    g_files[3].data = py;
    g_files[4].path = "methods/mix.ini";
    g_files[4].data = mix;
    g_files[4].size = sizeof(mix) - 1;

    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=bad\nengine=mixed\n"
                                       "dictionary=dict/py.dict\ntable_dictionary=dict/missing.dict"),
                                  NULL, 0) == PRIME_E_NOT_FOUND);
    CHECK(prime_engine_add_method(e, S("[method]\nid=bad\nengine=mixed\n"
                                       "table_dictionary=dict/py.dict"), py, g_files[3].size) ==
          PRIME_E_FORMAT);
    CHECK(!g_open_files);
    g_dict_reads = 0;
    CHECK(prime_engine_load_method(e, "mix") == PRIME_OK);
    CHECK(!g_dict_reads);
    fail_after = 1; /* second mapping fails after the first was validated */
    CHECK(prime_engine_open_method(e, 0) == PRIME_E_NOMEM);
    CHECK(!g_open_files);
    g_dict_reads = 0;
    prime_method_profile_t profile = { profile_tick };
    CHECK(prime_engine_open_method_profiled(e, 0, &profile) == PRIME_OK);
    CHECK(profile.crc_checked && profile.crc_ms == 2 && profile.validate_ms == 4);
    CHECK(prime_engine_add_method(e, S("[method]\nid=py\nengine=phonetic\ndictionary=dict/py.dict"),
                                  NULL, 0) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=t\nengine=table\ndictionary=dict/t.dict"),
                                  NULL, 0) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=w\nengine=mixed\ndictionary=dict/py.dict\n"
                                       "table_dictionary=dict/t.dict\n[mixed]\npriority=wubi_first\n"
                                       "table_completion=false\n"), NULL, 0) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=p\nengine=mixed\ndictionary=dict/py.dict\n"
                                       "table_dictionary=dict/t.dict\n[mixed]\npriority=pinyin_first"),
                                  NULL, 0) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=labels\nengine=mixed\ndictionary=dict/py.dict\n"
                                       "table_dictionary=dict/t.dict\n[mixed]\nshow_source=true\n"
                                       "show_wubi=true\ntable_label=\nphonetic_label=一二三四五\n"),
                                  NULL, 0) == PRIME_OK);
    g_log[0] = '\0';
    CHECK(prime_engine_add_method(e, S("[method]\nid=invalid\nengine=mixed\ndictionary=dict/py.dict\n"
                                       "table_dictionary=dict/t.dict\n[mixed]\nshow_source=true\n"
                                       "table_label=\xff\nphonetic_label=一二三四五x\n"),
                                  NULL, 0) == PRIME_OK);
    CHECK(strstr(g_log, "invalid option") != NULL);
    CHECK(g_dict_reads == 2 && g_open_files == 2);
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_set_enabled(ctx, true, NULL);
    run(ctx, &km, "ni");
    CHECK_STR(page(ctx), "你~拼音 w 悄~码表 补~x"); /* same text and end deduplicated */
    CHECK(t_select(ctx, 1) & PRIME_RESULT_COMMIT);
    CHECK_STR(t_taken(ctx), "悄");
    CHECK_STR(run(ctx, &km, "ggllnihao"), "一");
    CHECK_STR(page(ctx), "你好~拼音 wqvb 你~拼音 w");
    CHECK(t_select(ctx, 0) & PRIME_RESULT_COMMIT);
    CHECK_STR(t_taken(ctx), "你好");
    CHECK_STR(run(ctx, &km, "a lue "), "工形"); /* a corrected spelling loses */
    run(ctx, &km, "xian");
    CHECK_STR(page(ctx), "先~拼音 西~码表 西安~拼音 西~拼音 xian");
    CHECK(t_select(ctx, 3) & PRIME_RESULT_UPDATE);
    CHECK_STR(preedit(ctx), "西an"); /* same text, shorter coverage */
    CHECK(t_select(ctx, 0) & PRIME_RESULT_COMMIT);
    CHECK_STR(t_taken(ctx), "西安");
    prime_engine_set_learning(e, true);
    CHECK_STR(run(ctx, &km, "ni2"), "悄");
    run(ctx, &km, "ni");
    /* After a learned pick, exact table matches precede duplicate phonetic hits. */
    CHECK_STR(page(ctx), "悄~已学 ni 你~码表 补~x");
    prime_context_set_private(ctx, true);
    run(ctx, &km, "ni");
    CHECK_STR(page(ctx), "你~拼音 w 悄~码表 补~x");
    prime_context_set_private(ctx, false);
    prime_engine_set_learning(e, false);
    CHECK(prime_engine_clear_user(e, 0) == PRIME_OK);
    CHECK(prime_context_set_method(ctx, 5) == PRIME_OK);
    run(ctx, &km, "ni");
    CHECK_STR(page(ctx), "你~一二三四五 w 悄 补~x");
    run(ctx, &km, "nihao");
    CHECK_STR(page(ctx), "你好~一二三四五 wqvb 你~一二三四五 w");
    CHECK(prime_context_set_method(ctx, 6) == PRIME_OK);
    run(ctx, &km, "ni");
    CHECK_STR(page(ctx), "你 悄 补~x");
    CHECK(prime_context_set_method(ctx, 3) == PRIME_OK);
    run(ctx, &km, "ni");
    CHECK_STR(page(ctx), "悄 你");
    CHECK_STR(run(ctx, &km, "ggllnihao{Enter}"), "ggllnihao"); /* overflow off */
    CHECK(prime_context_set_method(ctx, 4) == PRIME_OK);
    CHECK_STR(run(ctx, &km, "a "), "啊");
    prime_context_destroy(ctx);
    check_atomic(e, &km, "ni{Down} {Backspace}xian4{Backspace}n ");
    check_atomic(e, &km, "ggllnihao ");
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0 && !g_open_files);
    g_files[3].path = g_files[4].path = NULL;
    free(py);
    free(table);
}

static char *read_source(const char *rel, size_t *len);

static void test_double_pinyin(void)
{
    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, t_read, t_free_file, t_log };
    prime_engine_t *e;
    prime_context_t *ctx;
    prime_keymap_t km;
    prime_keymap_load_default(&km, "sdl");
    g_files[3].path = "dict/pinyin.dict";
    void *py = build_phonetic(test_py_tsv, &g_files[3].size, NULL);
    g_files[3].data = py;
    g_dict_reads = 0;
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=py\nengine=phonetic\ndictionary=dict/pinyin.dict"),
                                  NULL, 0) == PRIME_OK);
    size_t len;
    char *ini = read_source("methods/shuangpin/flypy.ini", &len);
    CHECK(ini != NULL);
    g_files[4].path = "methods/flypy.ini";
    g_files[4].data = ini;
    g_files[4].size = len;
    CHECK(prime_engine_load_method(e, "flypy") == PRIME_OK);
    free(ini);
    g_files[4].path = NULL;
    /* Every allocation during lazy opening must be retryable. */
    for (int k = 0; k < 16; k++) {
        int before = allocs;
        fail_after = k;
        prime_status_t st = prime_engine_open_method(e, 1);
        fail_after = -1;
        if (st == PRIME_OK)
            break;
        CHECK(st == PRIME_E_NOMEM && allocs == before);
    }
    CHECK(prime_engine_open_method(e, 1) == PRIME_OK);
    ini = read_source("methods/shuangpin/mspy.ini", &len);
    CHECK(ini != NULL);
    CHECK(prime_engine_add_method(e, ini, len, NULL, 0) == PRIME_OK);
    free(ini);
    CHECK(g_dict_reads == 1 && g_open_files == 1);
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_set_enabled(ctx, true, NULL);
    CHECK_STR(run(ctx, &km, "xian "), "先");
    CHECK(prime_context_set_method(ctx, 1) == PRIME_OK);
    CHECK_STR(run(ctx, &km, "xian nihc "), "西安你好");
    CHECK(prime_context_set_method(ctx, 2) == PRIME_OK);
    CHECK_STR(run(ctx, &km, "xioj nihk "), "西安你好");
    CHECK(prime_context_set_method(ctx, 0) == PRIME_OK);
    CHECK_STR(run(ctx, &km, "xian lue "), "先略");

    /* A custom layout with aliases, non-contiguous labels and a punctuation final. */
    size_t size;
    void *small = build_phonetic("an\t安\t3\nma\t马\t1\nmo\t莫\t2\n", &size, NULL);
    CHECK(prime_engine_add_method(e, S("[method]\nid=custom\nengine=phonetic\n[phonetic]\n"
                                       "double_pinyin=true\n[initials]\nm=b\n[finals]\no=;\n"
                                       "[syllables]\nan=b;,aa\n"), small, size) == PRIME_OK);
    CHECK(prime_context_set_method(ctx, 3) == PRIME_OK);
    run(ctx, &km, "b;");
    CHECK_STR(page(ctx), "莫 安");
    CHECK_STR(run(ctx, &km, "b;2aa ba "), "安安马");
    CHECK(prime_engine_add_method(e, S("[method]\nid=bad\nengine=phonetic\n[phonetic]\n"
                                       "double_pinyin=true\n"), small, size) == PRIME_E_FORMAT);
    CHECK(prime_engine_add_method(e, S("[method]\nid=bad\nengine=phonetic\n[phonetic]\n"
                                       "double_pinyin=true\n[syllables]\nan=a\n"),
                                  small, size) == PRIME_E_FORMAT);
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(!allocs && !g_open_files);
    g_files[3].path = NULL;
    free(small);
    free(py);
}

static void test_fuzzy_pinyin(void)
{
    static const char data[] =
        "zhang\t张\t1000\nzang\t脏\t1000\nzhan\t站\t1100\nzan\t赞\t500\n"
        "zhong\t中\t800\nguo\t国\t700\nren\t人\t900\nzhong guo\t中国\t1000\n"
        "zhong guo ren\t中国人\t1600\nni\t你\t900\nli\t里\t1000\nri\t日\t1100\n"
        "hua\t花\t1000\nfa\t发\t1100\nhuang\t黄\t800\nhuan\t换\t900\n"
        "jiang\t江\t700\njian\t见\t800\n";
    static const char ini[] =
        "[method]\nid=pinyin\nengine=phonetic\n[phonetic]\n"
        "abbreviation=false\ncompletion=false\ncorrection=false\nfuzzy=true\nfuzzy_penalty=400\n"
        "[fuzzy_initial]\nzh=z\nl=n r\nh=f\n[fuzzy_final]\nang=an\n"
        "[fuzzy_syllable]\nfa=hua\nhua=fa\nfang=huang\n";
    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, NULL, NULL, t_log };
    prime_engine_t *e;
    prime_context_t *ctx;
    prime_keymap_t km;
    prime_keymap_load_default(&km, "sdl");
    size_t size;
    void *dict = build_phonetic(data, &size, NULL);
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=pinyin\nengine=phonetic\n[phonetic]\n"
                                       "fuzzy=true\n[fuzzy_final]\nan=a*\n"),
                                  dict, size) == PRIME_E_FORMAT);
    CHECK(prime_engine_add_method(e, S(ini), dict, size) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S("[method]\nid=other\nengine=phonetic\n[phonetic]\n"
                                       "fuzzy=true\n[fuzzy_initial]\nzh=z\n"),
                                  dict, size) == PRIME_OK);
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_set_enabled(ctx, true, NULL);

    /* Two changes cost 800, one costs 400. Preserve the raw input boundaries. */
    run(ctx, &km, "zhang");
    CHECK_STR(page(ctx), "张 赞 脏 站");
    run(ctx, &km, "zan");
    CHECK_STR(page(ctx), "赞 脏 站 张");
    run(ctx, &km, "zongguoren");
    CHECK_STR(preedit(ctx), "zong guo ren");
    CHECK_STR(page(ctx), "中国人 中国 中");
    CHECK_STR(run(ctx, &km, "zong'guoren2 "), "中国人");
    CHECK_STR(run(ctx, &km, "zongguoren{Enter}"), "zongguoren");
    run(ctx, &km, "zo'ng");
    CHECK(!strstr(page(ctx), "中"));

    /* Alternatives are independent, and finals match the entire written final. */
    run(ctx, &km, "ni");
    CHECK_STR(page(ctx), "你 里");
    run(ctx, &km, "li");
    CHECK_STR(page(ctx), "里 你 日");
    run(ctx, &km, "jiang");
    CHECK_STR(page(ctx), "江");
    run(ctx, &km, "huang");
    CHECK_STR(page(ctx), "黄");
    run(ctx, &km, "fa");
    CHECK_STR(page(ctx), "发 花");
    run(ctx, &km, "hua");
    CHECK_STR(page(ctx), "花 发");
    CHECK_STR(run(ctx, &km, "fuang "), "黄");
    CHECK_STR(run(ctx, &km, "fang "), "黄");

    CHECK(prime_context_set_method(ctx, 1) == PRIME_OK);
    run(ctx, &km, "zhang");
    CHECK_STR(page(ctx), "张");
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(!allocs);
    free(dict);
}

void test_phonetic(void)
{
    test_phonetic_dict();
    test_phonetic_corruption();
    test_mixed();
    test_double_pinyin();
    test_fuzzy_pinyin();

    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, NULL, NULL, t_log };
    prime_engine_t *e;
    prime_context_t *ctx;
    prime_keymap_t km;
    prime_state_t st;
    size_t psize, tsize;
    void *pdict = build_phonetic(test_py_tsv, &psize, NULL);
    void *tdict = build_dict(test_tsv, &tsize);

    prime_keymap_load_default(&km, "sdl");
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S(test_py_ini), pdict, psize) == PRIME_OK);
    CHECK(prime_engine_add_method(e, test_method_ini, strlen(test_method_ini), tdict, tsize) ==
          PRIME_OK);
    /* A phonetic method needs a phonetic dictionary. */
    CHECK(prime_engine_add_method(e, S("[method]\nid=p2\nengine=phonetic\n"), tdict, tsize) ==
          PRIME_E_FORMAT);
    CHECK(prime_engine_add_method(e, S("[method]\nid=p3\nengine=phonetic\n[phonetic]\n"
                                       "abbreviation_initials = abcd\n"),
                                  pdict, psize) == PRIME_OK); /* bad option: ignored */
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_set_enabled(ctx, true, NULL);

    /* Fail a partial selection, then fail the final commit. Both must be
     * retryable with the original candidate and no duplicate output. */
    run(ctx, &km, "zhongguoren");
    fail_after = 0;
    CHECK(t_select(ctx, 1) == T_NOMEM);
    CHECK_STR(preedit(ctx), "zhong guo ren");
    CHECK_STR(page(ctx), "中国人 中国 中");
    CHECK(t_select(ctx, 1) & PRIME_RESULT_UPDATE);
    fail_after = 0;
    CHECK(t_select(ctx, 0) == T_NOMEM);
    CHECK_STR(preedit(ctx), "中国ren");
    prime_context_get_state(ctx, &st);
    CHECK(st.commit_pending == 0);
    fail_after = 0;
    CHECK(t_enable(ctx, false) == T_NOMEM);
    prime_context_get_state(ctx, &st);
    CHECK(st.enabled && st.composing);
    CHECK(t_select(ctx, 0) & PRIME_RESULT_COMMIT);
    CHECK_STR(t_taken(ctx), "中国人");

    run(ctx, &km, "zhongguoren{Down}");
    prime_key_event_t comma = { .key = PRIME_KEY_CHAR, .code = ',', .text = ',' };
    prime_keymap_apply(&km, &comma);
    fail_after = 0;
    CHECK(t_key(ctx, &comma) == T_NOMEM);
    CHECK_STR(preedit(ctx), "zhong guo ren");
    prime_context_get_state(ctx, &st);
    CHECK(st.highlight == 1);
    CHECK(t_key(ctx, &comma) & PRIME_RESULT_COMMIT);
    CHECK_STR(t_taken(ctx), "中国人，");

    /* Sentence first, then words by input length and cost; syllable
     * boundaries of the best path in the preedit. */
    CHECK_STR(run(ctx, &km, "zhongguo"), "");
    CHECK_STR(preedit(ctx), "zhong guo");
    CHECK_STR(page(ctx), "中国 中 种");
    CHECK_STR(run(ctx, &km, "zhongguoren"), "");
    CHECK_STR(page(ctx), "中国人 中国 中");
    CHECK_STR(run(ctx, &km, "zhongguoren "), "中国人");
    CHECK_STR(run(ctx, &km, "nihao"), "");
    CHECK_STR(page(ctx), "你好 你"); /* not 你+h(ao)+啊: abbreviations pruned */
    CHECK_STR(run(ctx, &km, "xian"), "");
    CHECK_STR(page(ctx), "先 西安 西");
    CHECK_STR(run(ctx, &km, "xi'an"), "");
    CHECK_STR(preedit(ctx), "xi'an");
    CHECK_STR(page(ctx), "西安 西");
    CHECK_STR(run(ctx, &km, "xi''an "), "西安"); /* repeated separators ignored */

    /* Partial selection, then the rest; Backspace edits, then undoes. */
    CHECK_STR(run(ctx, &km, "zhongguoren2"), "");
    CHECK_STR(preedit(ctx), "中国ren");
    prime_segment_t seg[4];
    uint32_t nseg = 4;
    CHECK(prime_context_get_segments(ctx, seg, &nseg) == PRIME_OK && nseg == 2);
    CHECK(seg[0].start == 0 && seg[0].length == 6 && seg[0].status == PRIME_SEGMENT_CONVERTED);
    CHECK(seg[1].start == 6 && seg[1].length == 3 && seg[1].status == PRIME_SEGMENT_INPUT);
    CHECK_STR(page(ctx), "人");
    CHECK_STR(run(ctx, &km, "zhongguoren2 "), "中国人");
    CHECK_STR(run(ctx, &km, "zhongguoren2{Backspace}{Backspace}{Backspace}"), "");
    CHECK_STR(preedit(ctx), "中国");
    CHECK_STR(page(ctx), "");
    CHECK_STR(run(ctx, &km, "zhongguoren2{Backspace}{Backspace}{Backspace} "), "中国");
    CHECK_STR(run(ctx, &km, "zhongguoren2{Backspace}{Backspace}{Backspace}{Backspace}"), "");
    CHECK_STR(preedit(ctx), "zhong guo");
    CHECK_STR(run(ctx, &km, "zhongguoren2{Enter}"), "中国ren");

    /* Abbreviations, completion, corrections. */
    CHECK_STR(run(ctx, &km, "zg"), "");
    CHECK_STR(preedit(ctx), "z g");
    CHECK_STR(page(ctx), "中国 中 种");
    CHECK_STR(run(ctx, &km, "zhon"), "");
    CHECK_STR(page(ctx), "中 种");
    CHECK_STR(run(ctx, &km, "ni"), "");
    CHECK_STR(page(ctx), "你"); /* full spelling: no completion to nian */
    CHECK_STR(run(ctx, &km, "lue "), "略");
    CHECK_STR(run(ctx, &km, "lve "), "略");

    /* Letters no syllable explains pass through. */
    CHECK_STR(run(ctx, &km, "i "), "i");
    CHECK_STR(run(ctx, &km, "nii "), "你i");

    /* Paging, highlight, number keys beyond the list. */
    CHECK_STR(run(ctx, &km, "zhongguoren="), "");
    CHECK_STR(page(ctx), "种");
    CHECK_STR(run(ctx, &km, "zhongguoren=-{Down} "), "");
    CHECK_STR(preedit(ctx), "中国ren");
    CHECK_STR(run(ctx, &km, "ni9"), "");
    CHECK_STR(preedit(ctx), "ni");

    /* Enter, Esc, punctuation, other characters, the IME toggle. */
    CHECK_STR(run(ctx, &km, "nihao{Enter}"), "nihao");
    CHECK_STR(run(ctx, &km, "nihao{Esc}"), "");
    CHECK_STR(preedit(ctx), "");
    CHECK_STR(run(ctx, &km, "nihao,"), "你好，");
    CHECK_STR(run(ctx, &km, "nihaoA"), "你好A");
    CHECK_STR(run(ctx, &km, "zhongguoren2,"), "中国人，");
    CHECK_STR(run(ctx, &km, "'"), "'"); /* not composing, no [punct] entry */
    CHECK_STR(run(ctx, &km, "ni{F12}"), "ni");
    prime_context_set_enabled(ctx, true, NULL);
    CHECK_STR(run(ctx, &km, "a{Backspace}"), "");
    CHECK_STR(preedit(ctx), "");

    /* Input is limited to 64 letters. */
    char many[80];
    memset(many, 'a', 70);
    strcpy(many + 70, "{Enter}");
    const char *out = run(ctx, &km, many);
    CHECK(strlen(out) == 64);

    /* Switching methods mid-composition frees the working memory. */
    CHECK_STR(run(ctx, &km, "zhong{F11}"), "");
    prime_context_get_state(ctx, &st);
    CHECK(st.method == 1 && !st.composing);
    CHECK_STR(run(ctx, &km, "a "), "工");
    CHECK(prime_context_set_method(ctx, 0) == PRIME_OK);
    CHECK_STR(run(ctx, &km, "ni "), "你");

    /* Direct API. */
    run(ctx, &km, "zhongguoren");
    CHECK(t_select(ctx, 1) == (PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE));
    CHECK(t_select(ctx, 0) & PRIME_RESULT_COMMIT);
    CHECK_STR(t_taken(ctx), "中国人");
    run(ctx, &km, "nihao");
    CHECK(t_commit(ctx) & PRIME_RESULT_COMMIT);
    CHECK(t_resize(ctx, 1) == 0);

    /* A failed call changes nothing; its retry matches an undisturbed call. */
    check_atomic(e, &km, "zhongguoren2,");
    check_atomic(e, &km, "zhongguoren{Down} ");
    check_atomic(e, &km, "xi'an{Enter}");
    check_atomic(e, &km, "zhongguoren2{Backspace}{Backspace}");
    check_atomic(e, &km, "nihaoA");
    check_atomic(e, &km, "ni{F12}");
    check_atomic(e, &km, "zg{F11}a ");

    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0);
    /* A Zhuyin-like display crosses the allocation boundary before the
     * input limit. Fail each growth of both the sentence and preedit. */
    static const char display_ini[] =
        "[method]\nid=display\nengine=phonetic\n[preedit]\nn=ㄋ\ni=ㄧ\n";
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_add_method(e, S(display_ini), pdict, psize) == PRIME_OK);
    check_atomic(e, &km, "nininininininininininininini{Enter}");
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0);
    free(pdict);
    free(tdict);
}

/* ------------------------------------------------- learning (plan.md §6) */

/* A small file system for user dictionaries on top of t_read. */
static struct {
    char path[64];
    char *data;
    size_t size;
} g_fs[8];
static int g_fs_count, g_fs_writes;
static prime_status_t g_fs_read_error, g_fs_write_error;

static int fs_find(const char *path)
{
    for (int i = 0; i < g_fs_count; i++) {
        if (!strcmp(g_fs[i].path, path))
            return i;
    }
    return -1;
}

static prime_status_t fs_read(void *u, const char *path, void **data, size_t *size)
{
    int i = fs_find(path);
    if (!strncmp(path, "user/", 5) && g_fs_read_error)
        return g_fs_read_error;
    if (i < 0)
        return t_read(u, path, data, size);
    char *p = malloc(g_fs[i].size + 1);
    memcpy(p, g_fs[i].data, g_fs[i].size);
    *data = p;
    *size = g_fs[i].size;
    g_open_files++;
    return PRIME_OK;
}

static prime_status_t fs_write(void *u, const char *path, const void *data, size_t size)
{
    (void)u;
    if (g_fs_write_error)
        return g_fs_write_error;
    int i = fs_find(path);
    if (i < 0) {
        if (g_fs_count == 8)
            return PRIME_E_IO;
        i = g_fs_count++;
        snprintf(g_fs[i].path, sizeof(g_fs[i].path), "%s", path);
        g_fs[i].data = NULL;
    }
    free(g_fs[i].data);
    g_fs[i].data = malloc(size ? size : 1);
    memcpy(g_fs[i].data, data, size);
    g_fs[i].size = size;
    g_fs_writes++;
    return PRIME_OK;
}

static void fs_put(const char *path, const void *data, size_t size)
{
    prime_status_t saved = g_fs_write_error;
    g_fs_write_error = PRIME_OK;
    fs_write(NULL, path, data, size);
    g_fs_write_error = saved;
    g_fs_writes--;
}

static prime_status_t fs_restore(void *u, const char *path)
{
    char temp[64];
    snprintf(temp, sizeof(temp), "%s%s", path, PRIME_TEMP_SUFFIX);
    int i = fs_find(temp);
    if (i < 0)
        return PRIME_E_NOT_FOUND;
    prime_status_t st = fs_write(u, path, g_fs[i].data, g_fs[i].size);
    if (st == PRIME_OK) {
        g_fs_writes--;
        free(g_fs[i].data);
        g_fs[i] = g_fs[--g_fs_count];
    }
    return st;
}

static void fs_clear(void)
{
    for (int i = 0; i < g_fs_count; i++)
        free(g_fs[i].data);
    g_fs_count = 0;
}

static void test_user_format(void)
{
    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, NULL, NULL, t_log };
    prime_engine_t *e;
    prime_user_dict_t u, v;
    void *data;
    size_t size;

    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    memset(&u, 0, sizeof(u));
    memset(&v, 0, sizeof(v));
    u.state = PRIME_USER_READY;
    /* An empty dictionary round-trips. */
    CHECK(prime_user_serialize(e, &u, &data, &size) == PRIME_OK && size == 32);
    CHECK(prime_user_parse(e, &v, data, size) == PRIME_OK && v.count == 0);
    prime_free(e, data);

    CHECK(prime_user_learn(e, &u, S("a"), S("戈")));
    CHECK(prime_user_learn(e, &u, S("xian"), S("西安")));
    CHECK(prime_user_learn(e, &u, S("a"), S("戈")));
    CHECK(prime_user_learn(e, &u, S("a"), S("工")));
    /* Not learned: empty, too long, invalid UTF-8, control characters. */
    char big[300];
    memset(big, 'x', sizeof(big));
    CHECK(prime_user_learn(e, &u, "", 0, S("x")));
    CHECK(prime_user_learn(e, &u, big, sizeof(big), S("x")));
    CHECK(prime_user_learn(e, &u, S("a"), "\xff", 1));
    CHECK(prime_user_learn(e, &u, S("a\n"), S("x")));
    CHECK(u.count == 3 && u.clock == 4 && u.dirty);
    CHECK(u.v[0]->uses == 2 && u.v[0]->tick == 3);

    CHECK(prime_user_serialize(e, &u, &data, &size) == PRIME_OK);
    CHECK(prime_user_parse(e, &v, data, size) == PRIME_OK);
    CHECK(v.count == 3 && v.clock == 4 && !v.dirty && v.state == PRIME_USER_READY);
    CHECK(v.v[1]->key_len == 4 && !memcmp(v.v[1]->data, "xian西安", 10) && v.v[1]->tick == 2);

    /* Every truncation and every flipped byte is rejected, and nothing leaks. */
    uint8_t *bad = malloc(size);
    for (size_t n = 0; n < size; n++)
        CHECK(prime_user_parse(e, &v, data, n) == PRIME_E_FORMAT);
    for (size_t i = 0; i < size; i++) {
        memcpy(bad, data, size);
        bad[i] ^= 0x41;
        CHECK(prime_user_parse(e, &v, bad, size) == PRIME_E_FORMAT);
    }
    CHECK(v.count == 3); /* failed parses keep what was there */
    /* Consistent checksums over inconsistent content. */
    static const struct {
        size_t at;
        uint8_t value;
    } edits[] = {
        { 32, 9 },    /* tick 9 > clock 4 */
        { 36, 0 },    /* zero uses */
        { 40, 200 },  /* key runs past the end */
        { 42, 0xff }, /* invalid UTF-8 key */
        { 42, 9 },    /* control character */
    };
    for (size_t k = 0; k < sizeof(edits) / sizeof(edits[0]); k++) {
        memcpy(bad, data, size);
        bad[edits[k].at] = edits[k].value;
        uint32_t crc = prime_crc32(prime_crc32(0, bad, 24), bad + 32, size - 32);
        memcpy(bad + 24, &crc, 4);
        CHECK(prime_user_parse(e, &v, bad, size) == PRIME_E_FORMAT);
    }
    /* A duplicate entry. */
    {
        prime_user_dict_t d;
        memset(&d, 0, sizeof(d));
        d.state = PRIME_USER_READY;
        prime_user_learn(e, &d, S("k"), S("t"));
        prime_user_learn(e, &d, S("k"), S("u"));
        void *dd;
        size_t ds;
        CHECK(prime_user_serialize(e, &d, &dd, &ds) == PRIME_OK);
        uint8_t *p = dd;
        p[32 + 10 + 2 + 10 + 1] = 't'; /* second text u -> t */
        uint32_t crc = prime_crc32(prime_crc32(0, p, 24), p + 32, ds - 32);
        memcpy(p + 24, &crc, 4);
        CHECK(prime_user_parse(e, &v, dd, ds) == PRIME_E_FORMAT);
        prime_free(e, dd);
        prime_user_free(e, &d);
    }
    free(bad);
    prime_free(e, data);

    /* The least recently used entry makes room. */
    char key[16];
    for (int i = 0; i < PRIME_USER_MAX_ENTRIES + 10; i++) {
        int n = snprintf(key, sizeof(key), "k%d", i);
        CHECK(prime_user_learn(e, &u, key, (size_t)n, S("x")));
    }
    CHECK(u.count == PRIME_USER_MAX_ENTRIES);
    bool has_first = false, has_last = false;
    for (uint32_t i = 0; i < u.count; i++) {
        has_first |= u.v[i]->key_len == 2 && !memcmp(u.v[i]->data, "k0", 2);
        has_last |= u.v[i]->key_len == 5 && !memcmp(u.v[i]->data, "k4105", 5);
    }
    CHECK(!has_first && has_last);
    CHECK(prime_user_serialize(e, &u, &data, &size) == PRIME_OK);
    CHECK(prime_user_parse(e, &v, data, size) == PRIME_OK && v.count == PRIME_USER_MAX_ENTRIES);
    /* The index allocation may fail without losing the previous dictionary. */
    fail_after = 1;
    CHECK(prime_user_parse(e, &v, data, size) == PRIME_E_NOMEM && v.count == u.count);
    fail_after = -1;
    prime_free(e, data);
    /* The clock is renumbered before it overflows; use order is kept. */
    prime_user_free(e, &u);
    u.state = PRIME_USER_READY;
    prime_user_learn(e, &u, S("a"), S("1"));
    prime_user_learn(e, &u, S("b"), S("2"));
    u.v[0]->tick = UINT32_MAX - 5;
    u.v[1]->tick = UINT32_MAX - 2;
    u.clock = UINT32_MAX - 1;
    prime_user_learn(e, &u, S("c"), S("3"));
    CHECK(u.clock == 3 && u.count == 3);
    for (uint32_t i = 0; i < 3; i++)
        CHECK(u.v[i]->tick == (uint32_t)(u.v[i]->data[0] - 'a' + 1));

    prime_user_free(e, &u);
    prime_user_free(e, &v);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0);
}

static void *build_japanese_test(size_t *size)
{
    const char *tsv = "#! unknown_pos=1\n"
                      "あ\tA\t1\t1\t1\nあ\tX\t3\t1\t1\nあ\tX\t5\t1\t2\n"
                      "い\tY\t0\t2\t1\nあい\tZ\t7\t1\t1\n";
    uint16_t penalties[6] = { 0 }, matrix[9] = { 0 };
    uint8_t bits[3] = { 7, 7, 7 };
    matrix[1 * 3 + 2] = 100;
    const char *roma = "a\tあ\ni\tい\n", *half = "ア\tｱ\n";
    prime_dictbuild_t *b = prime_dictbuild_new(PRIME_DICT_KIND_JAPANESE);
    prime_dictbuild_grammar(b, 0, penalties, sizeof(penalties));
    prime_dictbuild_grammar(b, 1, matrix, sizeof(matrix));
    prime_dictbuild_grammar(b, 2, bits, sizeof(bits));
    prime_dictbuild_grammar(b, 3, S(roma));
    prime_dictbuild_grammar(b, 4, S(half));
    prime_dictbuild_load(b, S(tsv), "testjp");
    void *data = NULL;
    *size = 0;
    prime_dictbuild_finish(b, &data, size);
    prime_dictbuild_free(b);
    return data;
}

static void test_shared_user(const prime_host_t *host, const prime_keymap_t *km,
                             const void *dict, size_t dsize)
{
    prime_engine_t *a, *b;
    prime_context_t *x, *y, *secret;
    CHECK(prime_engine_create(host, &a) == PRIME_OK);
    CHECK(prime_engine_create(host, &b) == PRIME_OK);
    CHECK(prime_engine_enable_shared_user(a) == PRIME_OK);
    CHECK(prime_engine_enable_shared_user(b) == PRIME_OK);
    CHECK(prime_engine_add_method(a, S(test_method_ini), dict, dsize) == PRIME_OK);
    CHECK(prime_engine_add_method(b, S(test_method_ini), dict, dsize) == PRIME_OK);
    CHECK(prime_context_create(a, &x) == PRIME_OK);
    CHECK(prime_context_create(b, &y) == PRIME_OK);
    CHECK(prime_context_create(a, &secret) == PRIME_OK);
    prime_context_set_enabled(x, true, NULL);
    prime_context_set_enabled(y, true, NULL);
    prime_context_set_enabled(secret, true, NULL);
    prime_context_set_private(secret, true);
    CHECK_STR(run(x, km, "a2"), "戈");
    CHECK_STR(run(y, km, "a2"), "戈");
    run(secret, km, "a");
    CHECK_STR(page(secret), "工 戈 式~a");
    prime_context_set_private(secret, false); /* still composing privately */
    t_select(secret, 1);
    CHECK(a->methods[0]->user.clock == 1);
    prime_context_set_private(secret, false);
    run(secret, km, "a");
    CHECK_STR(page(secret), "戈 工 式~a");

    const void *one, *two;
    size_t n1, n2;
    CHECK(prime_engine_save_user(a, 0, true) == PRIME_E_UNSUPPORTED);
    CHECK(prime_engine_merge_user(a, 0, NULL, 0, &one, &n1) == PRIME_OK && one);
    CHECK(prime_engine_clear_user(a, 0) == PRIME_E_BUSY);
    CHECK(prime_engine_merge_user(a, 0, NULL, 0, &two, &n2) == PRIME_E_BUSY);
    /* A second pick arrives while the host is writing the first image. */
    CHECK_STR(run(x, km, "a2"), "工");
    CHECK(prime_engine_merge_user(b, 0, one, n1 - 1, &two, &n2) == PRIME_E_FORMAT);
    fail_after = 0;
    CHECK(prime_engine_merge_user(b, 0, one, n1, &two, &n2) == PRIME_E_NOMEM);
    fail_after = -1;
    CHECK(b->methods[0]->user.clock == 1 && prime_engine_method_dirty(b, 0));
    CHECK(prime_engine_merge_user(b, 0, one, n1, &two, &n2) == PRIME_OK && two);
    prime_engine_finish_user(b, 0, false);
    CHECK(prime_engine_user_dirty(b));
    CHECK(prime_engine_merge_user(b, 0, one, n1, &two, &n2) == PRIME_OK && two);
    CHECK(b->methods[0]->user.clock == 2 && b->methods[0]->user.v[0]->uses == 2);
    prime_engine_finish_user(a, 0, true);
    CHECK(prime_engine_method_dirty(a, 0));
    CHECK(prime_engine_merge_user(a, 0, two, n2, &one, &n1) == PRIME_OK && one);
    prime_engine_finish_user(b, 0, true);
    CHECK(prime_engine_merge_user(b, 0, one, n1, &two, &n2) == PRIME_OK && !two);
    prime_engine_finish_user(a, 0, true);
    CHECK(!prime_engine_user_dirty(a) && !prime_engine_user_dirty(b));
    CHECK(b->methods[0]->user.clock == 3 && b->methods[0]->user.v[0]->uses == 2);
    run(y, km, "a");
    /* Two independent picks beat a single, more recent correction. */
    CHECK_STR(page(y), "戈 工 式~a");
    CHECK_STR(run(y, km, "a1"), "戈");
    CHECK(prime_engine_merge_user(b, 0, NULL, 0, &two, &n2) == PRIME_OK && !two);
    CHECK(!prime_engine_user_dirty(b) && !b->methods[0]->user.count);
    CHECK(prime_engine_clear_user(a, 0) == PRIME_OK);
    CHECK(prime_engine_merge_user(a, 0, NULL, 0, &one, &n1) == PRIME_OK && one);
    prime_engine_finish_user(a, 0, true);
    prime_context_destroy(secret);
    prime_context_destroy(x);
    prime_context_destroy(y);
    CHECK(prime_engine_destroy(a) == PRIME_OK && prime_engine_destroy(b) == PRIME_OK);
}

void test_learning(void)
{
    test_user_format();

    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, fs_read, t_free_file, t_log, fs_write, fs_restore };
    prime_engine_t *e;
    prime_context_t *ctx, *other;
    prime_keymap_t km;
    size_t tsize, psize;
    void *tdict = build_dict(test_tsv, &tsize);
    void *pdict = build_phonetic(test_py_tsv, &psize, NULL);

    prime_keymap_load_default(&km, "sdl");
    fs_clear();
    test_shared_user(&host, &km, tdict, tsize);
    g_fs_writes = 0;
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(!prime_engine_learning(e));
    CHECK(prime_engine_load_config(e, S("[ime]\nlearning = yes\nsave_interval = 10\n")) ==
          PRIME_OK);
    CHECK(prime_engine_learning(e));
    CHECK(prime_engine_add_method(e, test_method_ini, strlen(test_method_ini), tdict, tsize) ==
          PRIME_OK);
    CHECK(prime_engine_add_method(e, S(test_py_ini), pdict, psize) == PRIME_OK);
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    CHECK(prime_context_create(e, &other) == PRIME_OK);
    prime_context_set_enabled(ctx, true, NULL);
    prime_context_set_enabled(other, true, NULL);

    /* Ties favour the latest choice. Completions are not learned. */
    run(ctx, &km, "a");
    CHECK_STR(page(ctx), "工 戈 式~a");
    CHECK_STR(run(ctx, &km, "a2"), "戈");
    CHECK(prime_engine_user_dirty(e));
    run(ctx, &km, "a");
    CHECK_STR(page(ctx), "戈 工 式~a");
    CHECK_STR(run(other, &km, "a{Down} "), "工"); /* shared by all contexts */
    run(ctx, &km, "a");
    CHECK_STR(page(ctx), "工 戈 式~a");
    CHECK_STR(run(ctx, &km, "a3"), "式");
    run(ctx, &km, "aa");
    CHECK_STR(page(ctx), "式 工~aa");
    CHECK(e->methods[0]->user.count == 2);
    /* Learning off: neither used nor recorded. */
    prime_engine_set_learning(e, false);
    run(ctx, &km, "a");
    CHECK_STR(page(ctx), "工 戈 式~a");
    CHECK_STR(run(ctx, &km, "a2"), "戈");
    CHECK(e->methods[0]->user.count == 2 && e->methods[0]->user.clock == 2);
    prime_engine_set_learning(e, true);

    /* Phonetic: a pick learns the word, picks over several words learn the
     * phrase; learned phrases lead the list and match longer input. */
    CHECK(prime_context_set_method(ctx, 1) == PRIME_OK);
    run(ctx, &km, "guo");
    CHECK_STR(page(ctx), "过 国");
    CHECK_STR(run(ctx, &km, "guo2"), "国");
    run(ctx, &km, "guo");
    CHECK_STR(page(ctx), "国 过");
    run(ctx, &km, "xian");
    CHECK_STR(page(ctx), "先 西安 西");
    CHECK_STR(run(ctx, &km, "xian3 "), "西安");
    run(ctx, &km, "xian");
    CHECK_STR(page(ctx), "西安 先 西");
    run(ctx, &km, "xianren");
    {
        prime_candidate_t c[16];
        uint32_t n = prime_context_get_candidates(ctx, 0, c, 16);
        int xian = -1, sen = -1;
        for (uint32_t i = 0; i < n; i++) {
            if (c[i].text_len == 6 && !memcmp(c[i].text, "西安", 6) && xian < 0)
                xian = (int)i;
            if (c[i].text_len == 3 && !memcmp(c[i].text, "先", 3) && sen < 0)
                sen = (int)i;
        }
        CHECK(xian >= 0 && sen >= 0 && xian < sen);
    }
    /* A learned word is offered only where the input splits into syllables
     * there: "nih" (ni + h for hao) is no prefix of "nihao" (ni + hao). */
    CHECK(prime_user_learn(e, &e->methods[1]->user, S("nih"), S("你和")));
    run(ctx, &km, "nih");
    CHECK(strncmp(page(ctx), "你和", 6) == 0);
    run(ctx, &km, "nihao");
    CHECK(strstr(page(ctx), "你和") == NULL);

    /* A call that fails learns nothing; its retry learns once. */
    {
        prime_user_dict_t *pu = &e->methods[1]->user;
        uint32_t count = pu->count, clock = pu->clock;
        bool failed = false;
        for (int k = 0; k < 64; k++) {
            prime_context_t *fresh;
            CHECK(prime_context_create(e, &fresh) == PRIME_OK);
            prime_context_set_enabled(fresh, true, NULL);
            prime_context_set_method(fresh, 1);
            run(fresh, &km, "nihao");
            fail_after = k;
            uint32_t r = t_select(fresh, 1); /* 你 of 你好 */
            bool reached = fail_after == -1;
            fail_after = -1;
            prime_context_destroy(fresh);
            if (r == T_NOMEM)
                failed = true;
            if (!reached)
                break; /* this call succeeded with every allocation */
            /* A failed call, or a failed allocation while learning (best
             * effort), learns nothing. */
            CHECK(pu->count == count && pu->clock == clock);
        }
        CHECK(failed && pu->count == count + 1);
    }

    /* Throttled saving: nothing before the interval, then everything. */
    CHECK(prime_engine_save_user(e, 1000, false) == PRIME_OK && g_fs_writes == 0);
    CHECK(prime_engine_save_user(e, 10999, false) == PRIME_OK && g_fs_writes == 0);
    CHECK(prime_engine_save_user(e, 11000, false) == PRIME_OK && g_fs_writes == 2);
    CHECK(fs_find("user/t.dict") >= 0 && fs_find("user/py.dict") >= 0);
    CHECK(!prime_engine_user_dirty(e));
    CHECK(prime_engine_save_user(e, 99999, true) == PRIME_OK && g_fs_writes == 2);
    /* Read-only media: the change stays, the save is retried later. */
    run(ctx, &km, "guo2");
    g_fs_write_error = PRIME_E_IO;
    CHECK(prime_engine_save_user(e, 0, true) == PRIME_E_IO && prime_engine_user_dirty(e));
    CHECK(prime_engine_save_user(e, 5000, false) == PRIME_OK && prime_engine_user_dirty(e));
    g_fs_write_error = PRIME_OK;
    CHECK(prime_engine_save_user(e, 10000, false) == PRIME_OK && !prime_engine_user_dirty(e));

    prime_context_destroy(ctx);
    prime_context_destroy(other);
    CHECK(prime_engine_destroy(e) == PRIME_OK);

    /* A new engine reads what was saved. */
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    prime_engine_set_learning(e, true);
    CHECK(prime_engine_add_method(e, test_method_ini, strlen(test_method_ini), tdict, tsize) ==
          PRIME_OK);
    CHECK(prime_engine_add_method(e, S(test_py_ini), pdict, psize) == PRIME_OK);
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_set_enabled(ctx, true, NULL);
    run(ctx, &km, "a");
    CHECK_STR(page(ctx), "工 戈 式~a");
    run(ctx, &km, "aa");
    CHECK_STR(page(ctx), "式 工~aa");
    prime_context_set_method(ctx, 1);
    run(ctx, &km, "xian");
    CHECK_STR(page(ctx), "西安 先 西");
    /* Cap even extreme legacy counts. After enough unrelated selections a
     * new choice wins. Long keys survive a full set of frequent prefixes. */
    prime_user_dict_t *freq = &e->methods[1]->user;
    CHECK(prime_user_learn(e, freq, S("abc"), S("old")));
    freq->v[freq->count - 1]->uses = UINT32_MAX;
    CHECK(prime_user_learn(e, freq, S("abc"), S("new")));
    prime_user_hit_t hit;
    CHECK(prime_ctx_user_lookup(ctx, S("abc"), &hit, 1) == 1 && !memcmp(hit.text, "old", 3));
    for (int i = 0; i < 384; i++)
        CHECK(prime_user_learn(e, freq, S("a"), S("short")));
    CHECK(prime_ctx_user_lookup(ctx, S("abc"), &hit, 1) == 1 && !memcmp(hit.text, "new", 3));
    CHECK(prime_ctx_user_prefixes(ctx, S("abc"), &hit, 1) == 1 && hit.key_len == 3);
    /* Forget: saved as an empty dictionary. */
    CHECK(prime_engine_clear_user(e, 1) == PRIME_OK && prime_engine_user_dirty(e));
    run(ctx, &km, "xian");
    CHECK_STR(page(ctx), "先 西安 西");
    CHECK(prime_engine_save_user(e, 0, true) == PRIME_OK);
    int py = fs_find("user/py.dict");
    CHECK(py >= 0 && g_fs[py].size == 32);
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);

    /* Loading: a damaged file falls back to the temporary copy; an
     * unreadable one blocks learning and saving (it may still be good). */
    int t = fs_find("user/t.dict");
    size_t good_size = g_fs[t].size;
    char *good = malloc(good_size);
    memcpy(good, g_fs[t].data, good_size);
    fs_put("user/t.dict" PRIME_TEMP_SUFFIX, good, good_size);
    g_fs[t].data[good_size - 1] ^= 1;
    for (int round = 0; round < 3; round++) {
        if (round == 1) { /* both damaged */
            t = fs_find("user/t.dict");
            fs_put("user/t.dict", "junk", 4);
            fs_put("user/t.dict" PRIME_TEMP_SUFFIX, "junk", 4);
        }
        if (round == 2)
            g_fs_read_error = PRIME_E_IO;
        CHECK(prime_engine_create(&host, &e) == PRIME_OK);
        CHECK(prime_engine_add_method(e, test_method_ini, strlen(test_method_ini), tdict,
                                      tsize) == PRIME_OK);
        prime_engine_set_learning(e, true);
        const prime_user_dict_t *pu = &e->methods[0]->user;
        CHECK(pu->state == (round == 2 ? PRIME_USER_BLOCKED : PRIME_USER_READY));
        CHECK(pu->count == (round == 0 ? 2u : 0u));
        CHECK(prime_context_create(e, &ctx) == PRIME_OK);
        prime_context_set_enabled(ctx, true, NULL);
        CHECK_STR(run(ctx, &km, "a2"), "戈");
        CHECK(prime_engine_user_dirty(e) == (round != 2));
        int writes = g_fs_writes;
        g_fs_read_error = PRIME_OK;
        prime_context_destroy(ctx);
        if (round == 0) {
            g_fs_write_error = PRIME_E_IO;
            CHECK(prime_engine_save_user(e, 0, true) == PRIME_E_IO);
            CHECK(prime_engine_user_dirty(e) && g_fs_writes == writes);
            int tmp = fs_find("user/t.dict" PRIME_TEMP_SUFFIX);
            CHECK(tmp >= 0 && g_fs[tmp].size == good_size &&
                  memcmp(g_fs[tmp].data, good, good_size) == 0);
            g_fs_write_error = PRIME_OK;
        }
        CHECK(prime_engine_save_user(e, 0, true) == PRIME_OK);
        CHECK(g_fs_writes == writes + (round != 2));
        CHECK(prime_engine_destroy(e) == PRIME_OK);
    }
    free(good);

    /* Japanese: a segment the user picked is learned at commit and used for
     * the next conversion of the same reading. */
    size_t jsize;
    void *jdict = build_japanese_test(&jsize);
    CHECK(jdict != NULL);
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    prime_engine_set_learning(e, true);
    CHECK(prime_engine_add_method(e, S("[method]\nid=testjp\nengine=japanese\n"), jdict, jsize) ==
          PRIME_OK);
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_set_enabled(ctx, true, NULL);
    run(ctx, &km, "ai ");
    CHECK_STR(preedit(ctx), "XY");
    CHECK(strncmp(page(ctx), "X A", 3) == 0);
    CHECK_STR(run(ctx, &km, "ai 2{Enter}"), "AY");
    run(ctx, &km, "ai ");
    CHECK_STR(preedit(ctx), "AY");
    CHECK(strncmp(page(ctx), "A X", 3) == 0);
    /* Confirming the first option counts. One correction cannot displace it. */
    CHECK_STR(run(ctx, &km, "ai {Enter}"), "AY");
    CHECK_STR(run(ctx, &km, "ai 2{Enter}"), "XY");
    run(ctx, &km, "ai ");
    CHECK_STR(preedit(ctx), "AY");
    CHECK_STR(run(ctx, &km, "ai 2{Enter}"), "XY");
    run(ctx, &km, "ai ");
    CHECK_STR(preedit(ctx), "XY");
    /* F7 is a choice too. */
    CHECK_STR(run(ctx, &km, "ai {F7}{Enter}"), "アY");
    run(ctx, &km, "ai ");
    CHECK_STR(preedit(ctx), "XY");
    CHECK_STR(run(ctx, &km, "ai {F7}{Enter}"), "アY");
    run(ctx, &km, "ai ");
    CHECK_STR(preedit(ctx), "アY");
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    free(jdict);

    fs_clear();
    CHECK(allocs == 0 && g_open_files == 0);
    free(tdict);
    free(pdict);
}

/* ------------------------------------------------------------- hangul */

static char *read_source(const char *rel, size_t *len)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", PRIME_SOURCE_DIR, rel);
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    *len = fread(buf, 1, (size_t)n, f);
    buf[*len] = '\0';
    fclose(f);
    return buf;
}

/* Two-set keys of each modern initial, medial and final (final 0: none). */
static const char *const hg_initial[19] = { "r", "R", "s", "e", "E", "f", "a", "q", "Q", "t",
                                            "T", "d", "w", "W", "c", "z", "x", "v", "g" };
static const char *const hg_medial[21] = { "k",  "o",  "i",  "O", "j", "p",  "u",
                                           "P",  "h",  "hk", "ho", "hl", "y", "n",
                                           "nj", "np", "nl", "b", "m", "ml", "l" };
static const char *const hg_final[28] = { "",   "r",  "R",  "rt", "s",  "sw", "sg",
                                          "e",  "f",  "fr", "fa", "fq", "ft", "fx",
                                          "fv", "fg", "a",  "q",  "qt", "t",  "T",
                                          "d",  "w",  "c",  "z",  "x",  "v",  "g" };

static uint32_t hg_press(prime_context_t *ctx, const prime_keymap_t *km, prime_key_t key,
                         uint32_t text, uint16_t mods)
{
    prime_key_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.key = (uint16_t)key;
    ev.text = text;
    ev.code = text >= 'A' && text <= 'Z' ? text + 32 : text;
    ev.mods = mods;
    prime_keymap_apply(km, &ev);
    return t_key(ctx, &ev);
}

/* Every modern syllable from its keys, Backspace back to nothing one jamo
 * per key, and the commit action. */
static void test_hangul_syllables(prime_context_t *ctx, const prime_keymap_t *km)
{
    const uint32_t done = PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
    unsigned bad = 0;
    for (uint32_t l = 0; l < 19; ++l) {
        for (uint32_t v = 0; v < 21; ++v) {
            for (uint32_t t = 0; t < 28; ++t) {
                char keys[16], want[8];
                snprintf(keys, sizeof(keys), "%s%s%s", hg_initial[l], hg_medial[v],
                         hg_final[t]);
                want[prime_utf8_encode(0xac00u + (l * 21u + v) * 28u + t, want)] = '\0';
                const char *out = run(ctx, km, keys);
                bool ok = !out[0] && !strcmp(preedit(ctx), want);
                for (size_t i = strlen(keys); ok && i > 0; --i) {
                    uint32_t r = hg_press(ctx, km, PRIME_KEY_BACKSPACE, 0, 0);
                    ok = r == done && !preedit(ctx)[0] == (i == 1);
                }
                ok = ok && hg_press(ctx, km, PRIME_KEY_BACKSPACE, 0, 0) == 0;
                out = run(ctx, km, keys);
                ok = ok && !out[0] && t_commit(ctx) == (done | PRIME_RESULT_COMMIT) &&
                     !strcmp(t_taken(ctx), want) &&
                     !preedit(ctx)[0];
                if (!ok && !bad++)
                    fprintf(stderr, "hangul: %s should make %s\n", keys, want);
            }
        }
    }
    CHECK(bad == 0);
}

void test_hangul(void)
{
    const uint32_t done = PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE;
    int allocs = 0;
    prime_host_t host = { &allocs, t_alloc, t_free, NULL, NULL, t_log };
    prime_engine_t *e;
    prime_context_t *ctx;
    prime_keymap_t km;
    size_t len;
    char *ini = read_source("methods/hangul/hangul2.ini", &len);

    CHECK(ini != NULL);
    if (!ini)
        return;
    prime_keymap_load_default(&km, "sdl");
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    g_log[0] = '\0';
    CHECK(prime_engine_add_method(e, ini, len, NULL, 0) == PRIME_OK);
    CHECK_STR(g_log, ""); /* every option is valid */
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    t_enable(ctx, true);

    test_hangul_syllables(ctx, &km);

    /* Caps Lock does not change the jamo; Shift does. */
    run(ctx, &km, "");
    CHECK(hg_press(ctx, &km, PRIME_KEY_CHAR, 'R', PRIME_MOD_CAPS_LOCK) == done);
    CHECK_STR(preedit(ctx), "ㄱ");
    hg_press(ctx, &km, PRIME_KEY_CHAR, 'K', PRIME_MOD_CAPS_LOCK);
    hg_press(ctx, &km, PRIME_KEY_CHAR, 'r', PRIME_MOD_CAPS_LOCK | PRIME_MOD_SHIFT);
    CHECK_STR(preedit(ctx), "갂");

    /* Enter commits the syllable and goes on to the application. */
    run(ctx, &km, "gks");
    CHECK(hg_press(ctx, &km, PRIME_KEY_ENTER, '\r', 0) ==
          (PRIME_RESULT_COMMIT | PRIME_RESULT_UPDATE));
    CHECK_STR(t_taken(ctx), "한");
    CHECK_STR(preedit(ctx), "");
    /* Turning the IME off commits it too. */
    run(ctx, &km, "gks");
    CHECK(t_enable(ctx, false) == (done | PRIME_RESULT_COMMIT | PRIME_RESULT_STATE));
    CHECK_STR(t_taken(ctx), "한");
    t_enable(ctx, true);
    /* No candidates to select; reset discards. */
    run(ctx, &km, "gks");
    CHECK(t_select(ctx, 0) == T_ERROR);
    CHECK(t_reset(ctx) == PRIME_RESULT_UPDATE);
    CHECK_STR(preedit(ctx), "");
    CHECK_STR(t_taken(ctx), "");

    /* State another engine left in the shared union is ignored. */
    memset(&ctx->u, 0xff, sizeof(ctx->u));
    CHECK_STR(run(ctx, &km, "rk"), "");
    CHECK_STR(preedit(ctx), "가");
    prime_context_destroy(ctx);

    /* Combinations come from the method file: doubled consonants from two
     * presses, as in libhangul's default table. */
    CHECK(prime_engine_add_method(e, S("[method]\nid=h2\nengine=hangul\n[hangul]\n"
                                       "r = ㄱ\nk = ㅏ\ninitial.ㄱㄱ = ㄲ\nfinal.ㄱㄱ = ㄲ\n"),
                                  NULL, 0) == PRIME_OK);
    CHECK_STR(g_log, "");
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    CHECK(prime_context_set_method(ctx, prime_engine_find_method(e, "h2")) == PRIME_OK);
    t_enable(ctx, true);
    CHECK_STR(run(ctx, &km, "rr"), "");
    CHECK_STR(preedit(ctx), "ㄲ");
    CHECK_STR(run(ctx, &km, "rkrr"), "");
    CHECK_STR(preedit(ctx), "갂");
    CHECK_STR(run(ctx, &km, "rkrrk"), "각");
    CHECK_STR(preedit(ctx), "가");
    CHECK_STR(run(ctx, &km, "rkRk"), "가"); /* no R entry: Shift types ㄱ */
    CHECK_STR(preedit(ctx), "가");
    prime_context_destroy(ctx);

    /* Invalid options are ignored (and logged). */
    static const char *const bad[] = {
        "a = ㄳ\n",             /* not an initial */
        "a = 가\n",             /* not a jamo */
        "a = ㄱㄴ\n",           /* two jamo */
        "medial.ㅏㅏㅏ = ㅘ\n", /* three jamo */
        "medial.ㄱㅏ = ㅘ\n",   /* not a vowel */
        "final.ㄱㄸ = ㄳ\n",    /* ㄸ is not a final */
        "initial.ㄸㄸ = ㄳ\n",  /* ㄸ cannot turn into a final */
        "initial.ㄱㅏ = ㄲ\n",  /* not an initial */
        "middle.ㅗㅏ = ㅘ\n",   /* unknown role */
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        char buf[128];
        int n = snprintf(buf, sizeof(buf), "[method]\nid=bad%u\nengine=hangul\n[hangul]\n%s",
                         (unsigned)i, bad[i]);
        g_log[0] = '\0';
        CHECK(prime_engine_add_method(e, buf, (size_t)n, NULL, 0) == PRIME_OK);
        CHECK(strstr(g_log, "invalid option") != NULL);
    }

    /* A call that runs out of memory changes nothing (plan.md §6). */
    check_atomic(e, &km, "dkssudgktpdy.rt{Backspace}k{Esc}gks{Enter}");

    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0);
    free(ini);
}
