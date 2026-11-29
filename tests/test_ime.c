/* SPDX-License-Identifier: MPL-2.0 */
/* Host unit tests: *.dict builder and reader, engine / context API and the
 * table engine. */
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

static void *t_alloc(void *u, size_t n)
{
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

/* In-memory files: methods/t.ini (plus "dictionary = dict/t.dict") and
 * dict/t.dict. */
static struct {
    const char *path;
    const void *data;
    size_t size;
} g_files[2] = { { "methods/t.ini", NULL, 0 }, { "dict/t.dict", NULL, 0 } };
static int g_open_files;

static prime_status_t t_read(void *u, const char *path, void **data, size_t *size)
{
    (void)u;
    for (int i = 0; i < 2; i++) {
        if (strcmp(path, g_files[i].path) != 0)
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

/* Type a key sequence (harness syntax subset) into an "editor" string. */
static void type(prime_context_t *ctx, const prime_keymap_t *km, const char *keys, char *out,
                 size_t size)
{
    size_t pos = 0, len = strlen(keys), olen = strlen(out);

    while (pos < len) {
        prime_key_event_t ev;
        memset(&ev, 0, sizeof(ev));
        if (keys[pos] == '{') {
            const char *close = strchr(keys + pos, '}');
            prime_key_binding_t b;
            CHECK(close && prime_key_binding_parse(keys + pos + 1,
                                                   (size_t)(close - keys - pos - 1),
                                                   &b) == PRIME_OK);
            if (!close)
                return;
            pos = (size_t)(close - keys) + 1;
            ev.key = b.key;
            ev.mods = b.mods;
            ev.code = b.code;
            ev.text = b.key == PRIME_KEY_CHAR ? b.code : b.key == PRIME_KEY_SPACE ? ' ' : 0;
        } else {
            uint32_t cp;
            pos += prime_utf8_decode(keys + pos, len - pos, &cp);
            ev.key = cp == ' ' ? PRIME_KEY_SPACE : PRIME_KEY_CHAR;
            ev.text = cp;
            ev.code = cp >= 'A' && cp <= 'Z' ? cp + 32 : cp;
            ev.mods = cp >= 'A' && cp <= 'Z' ? PRIME_MOD_SHIFT : 0;
        }
        prime_keymap_apply(km, &ev);
        uint32_t r = prime_context_process_key(ctx, &ev);
        size_t clen;
        const char *c = prime_context_commit_text(ctx, &clen);
        CHECK(!clen == !(r & PRIME_RESULT_COMMIT));
        if (olen + clen < size) {
            memcpy(out + olen, c, clen);
            olen += clen;
        }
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
    prime_context_reset(ctx);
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
    CHECK_STR(run(ctx, &km, "ab,"), "ab,");
    CHECK(prime_context_set_enabled(ctx, true) == PRIME_RESULT_STATE);

    /* Exact candidates first, then completions by cost with the rest of the
     * code as a hint; duplicates of exact matches are dropped. */
    CHECK_STR(run(ctx, &km, "a"), "");
    CHECK_STR(preedit(ctx), "a");
    CHECK_STR(page(ctx), "工 戈 式~a");
    prime_context_get_state(ctx, &st);
    CHECK(st.composing && st.candidate_count == 8 && st.page_size == 3 && st.page_start == 0);
    prime_segment_t seg;
    CHECK(prime_context_get_segments(ctx, &seg, 1) == 1);
    CHECK(seg.start == 0 && seg.length == 1 && seg.status == PRIME_SEGMENT_INPUT);

    CHECK_STR(run(ctx, &km, "a "), "工");
    CHECK_STR(run(ctx, &km, "a2"), "戈");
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

    /* IME toggle: off commits the raw input; method_next turns it on. */
    CHECK_STR(run(ctx, &km, "ab{F12}c"), "abc");
    prime_context_get_state(ctx, &st);
    CHECK(!st.enabled);
    CHECK_STR(run(ctx, &km, "{F11}a "), "工");
    CHECK_STR(run(ctx, &km, "{F12}{F12}a "), "工");

    /* Direct API. */
    run(ctx, &km, "a");
    CHECK(prime_context_highlight_candidate(ctx, 4) == PRIME_RESULT_UPDATE);
    prime_context_get_state(ctx, &st);
    CHECK(st.highlight == 4 && st.page_start == 3);
    uint32_t r = prime_context_select_candidate(ctx, 1);
    CHECK(r & PRIME_RESULT_COMMIT);
    size_t clen;
    const char *ct = prime_context_commit_text(ctx, &clen);
    CHECK(clen == strlen("戈") && memcmp(ct, "戈", clen) == 0);
    CHECK(prime_context_select_candidate(ctx, 0) == 0); /* nothing composed */
    run(ctx, &km, "ab");
    CHECK(prime_context_commit(ctx) & PRIME_RESULT_COMMIT);
    ct = prime_context_commit_text(ctx, &clen);
    CHECK(clen == 2 && memcmp(ct, "ab", 2) == 0);
    run(ctx, &km, "ab");
    CHECK(prime_context_resize_segment(ctx, 1) == 0);
    CHECK(prime_context_reset(ctx) == PRIME_RESULT_UPDATE);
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
    CHECK(prime_context_process_key(ctx, &ev) == 0);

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
    const char *cfg = "[ime]\nmethods = t, missing, t\nenabled = yes\nverify_checksum = no\n";
    CHECK(prime_engine_load_config(e, S(cfg)) == PRIME_E_NOT_FOUND);
    CHECK(prime_engine_method_count(e) == 1); /* "missing" fails, second "t" too */
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);
    prime_context_get_state(ctx, &st);
    CHECK(st.enabled);
    CHECK_STR(run(ctx, &km, "b "), "了");
    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    CHECK(allocs == 0 && g_open_files == 0);
    free(dict);
}
