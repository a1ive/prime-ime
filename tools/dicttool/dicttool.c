/* SPDX-License-Identifier: MPL-2.0 */
/*
 * dicttool: build and inspect PRIME *.dict files (host tool).
 *
 *   dicttool build [-k table|phonetic] -o OUT.dict IN.tsv
 *   dicttool build -k japanese [--quantize] --grammar PCST CONN BNDY ROMA HWID -o OUT.dict IN.tsv
 *   dicttool info FILE.dict
 *   dicttool lookup FILE.dict KEY...
 *   dicttool predict FILE.dict PREFIX [LIMIT]
 *   dicttool bench FILE.dict          time lookups and prefix enumeration
 *
 * IN.tsv is written by tools/dictgen/dictgen.py (format: dictbuild.h).
 * Keys of phonetic dictionaries are given as space-separated syllables
 * ("zhong guo").
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dictbuild.h"
#include "prime_dict.h"
#include "prime_utf8.h"

static void usage(void)
{
    fprintf(stderr,
            "usage: dicttool build [-k table|phonetic] -o OUT.dict IN.tsv\n"
            "       dicttool build -k japanese [--quantize] --grammar PCST CONN BNDY ROMA HWID -o OUT.dict IN.tsv\n"
            "       dicttool info FILE.dict\n"
            "       dicttool lookup FILE.dict KEY...\n"
            "       dicttool predict FILE.dict PREFIX [LIMIT]\n"
            "       dicttool bench FILE.dict\n");
    exit(2);
}

static void *read_all(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = malloc(n > 0 ? (size_t)n : 1);
    if (!p || (n > 0 && fread(p, 1, (size_t)n, f) != (size_t)n)) {
        fprintf(stderr, "%s: read error\n", path);
        free(p);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *size = (size_t)n;
    return p;
}

static int cmd_build(int argc, char **argv)
{
    const char *out = NULL, *in = NULL;
    uint32_t kind = PRIME_DICT_KIND_TABLE;
    char **grammar = NULL;
    bool quantize = false;
    void *sections[5] = {0};

    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) {
            out = argv[++i];
        } else if (!strcmp(argv[i], "--quantize")) {
            quantize = true;
        } else if (!strcmp(argv[i], "--grammar") && i + 5 < argc) {
            grammar = argv + i + 1;
            i += 5;
        } else if (!strcmp(argv[i], "-k") && i + 1 < argc) {
            const char *k = argv[++i];
            if (!strcmp(k, "table"))
                kind = PRIME_DICT_KIND_TABLE;
            else if (!strcmp(k, "japanese"))
                kind = PRIME_DICT_KIND_JAPANESE;
            else if (!strcmp(k, "phonetic"))
                kind = PRIME_DICT_KIND_PHONETIC;
            else {
                fprintf(stderr, "dicttool: unknown kind '%s'\n", k);
                return 2;
            }
        } else if (argv[i][0] != '-' && !in) {
            in = argv[i];
        } else {
            usage();
        }
    }
    if (!out || !in || (grammar != NULL) != (kind == PRIME_DICT_KIND_JAPANESE) ||
        (quantize && !grammar))
        usage();

    size_t size;
    char *src = read_all(in, &size);
    if (!src)
        return 1;
    prime_dictbuild_t *b = prime_dictbuild_new(kind);
    void *data = NULL;
    size_t dsize = 0;
    int rc = 1;
    if (b && grammar) {
        for (unsigned i = 0; i < 5; ++i) {
            size_t bytes;
            sections[i] = read_all(grammar[i], &bytes);
            if (!sections[i])
                goto done;
            if (i == 1 && quantize) {
                if (bytes % sizeof(uint16_t)) {
                    fprintf(stderr, "dicttool: truncated connection matrix\n");
                    goto done;
                }
                bytes /= sizeof(uint16_t);
                uint16_t *values = sections[i];
                uint8_t *codes = sections[i];
                for (size_t k = 0; k < bytes; ++k) {
                    unsigned v = values[k];
                    unsigned q = (v + PRIME_DICT_COST_STEP / 2) / PRIME_DICT_COST_STEP;
                    codes[k] = v == PRIME_DICT_COST_INVALID ? UINT8_MAX :
                               (uint8_t)(q < UINT8_MAX ? q : UINT8_MAX - 1);
                }
            }
            prime_dictbuild_grammar(b, i, sections[i], bytes);
        }
    }
    if (!b) {
        fprintf(stderr, "dicttool: out of memory\n");
    } else if (prime_dictbuild_load(b, src, size, in) ||
               prime_dictbuild_finish(b, &data, &dsize)) {
        fprintf(stderr, "dicttool: %s\n", prime_dictbuild_error(b));
    } else {
        FILE *f = fopen(out, "wb");
        if (!f || fwrite(data, 1, dsize, f) != dsize || fclose(f) != 0) {
            perror(out);
            remove(out);
        } else {
            prime_dictbuild_stats_t st;
            prime_dictbuild_get_stats(b, &st);
            printf("%s: %u keys, %u entries (%u duplicates dropped), %u symbols, "
                   "%u trie units (%.1f%% used), %u bytes of text, %zu bytes\n",
                   out, st.keys, st.entries, st.dropped, st.alphabet, st.units,
                   st.units ? 100.0 * st.used_units / st.units : 0.0, st.strings_size, dsize);
            if (kind == PRIME_DICT_KIND_PHONETIC)
                printf("%u syllables\n", st.syllables);
            rc = 0;
        }
    }
done:
    for (unsigned i = 0; i < 5; ++i)
        free(sections[i]);
    free(data);
    prime_dictbuild_free(b);
    free(src);
    return rc;
}

static void *open_dict(const char *path, prime_dict_t *d)
{
    size_t size;
    void *data = read_all(path, &size);
    if (!data)
        return NULL;
    prime_status_t st = prime_dict_open(d, data, size, PRIME_DICT_OPEN_VERIFY_CHECKSUM);
    if (st != PRIME_OK) {
        fprintf(stderr, "%s: not a valid dictionary (%d)\n", path, st);
        free(data);
        return NULL;
    }
    return data;
}

static void print_entries(const prime_dict_t *d, uint32_t key)
{
    uint32_t first, n = prime_dict_key_entries(d, key, &first);
    for (uint32_t i = 0; i < n; i++) {
        prime_dict_entry_view_t e;
        if (prime_dict_entry(d, first + i, &e))
            printf("  %.*s\t%u\n", (int)e.text_len, e.text, e.cost);
    }
}

typedef struct {
    const prime_dict_t *d;
    long left;
} predict_ctx_t;

/* Key at node, printable: phonetic keys are spelled out. */
static void print_key(const prime_dict_t *d, uint32_t node)
{
    char path[PRIME_DICT_MAX_KEY_LEN * 4 + 1];
    size_t len = prime_dict_node_path(d, node, path, sizeof(path));
    if (d->kind != PRIME_DICT_KIND_PHONETIC) {
        printf("%s", path);
        return;
    }
    size_t pos = 0;
    while (pos < len) {
        uint32_t cp;
        size_t start = pos;
        pos += prime_utf8_decode(path + pos, len - pos, &cp);
        const char *s;
        size_t n;
        if (!prime_dict_syllable(d, prime_dict_label(d, cp), &s, &n)) {
            s = "?";
            n = 1;
        }
        size_t w = 0;
        while (w < n && s[w] != ' ')
            w++;
        printf("%s%.*s", start ? " " : "", (int)w, s);
    }
}

/* Key argument as the dictionary spells it. */
static const char *key_arg(const prime_dict_t *d, const char *arg, char *buf, size_t size)
{
    if (d->kind != PRIME_DICT_KIND_PHONETIC)
        return arg;
    size_t n = prime_dictbuild_phonetic_key(d->syllables, d->syllables_size, arg, buf, size - 1);
    buf[n] = '\0';
    return buf;
}

static bool predict_cb(void *user, uint32_t key, uint32_t node, uint32_t depth)
{
    predict_ctx_t *c = user;
    print_key(c->d, node);
    printf(" (+%u)\n", depth);
    print_entries(c->d, key);
    return --c->left > 0;
}

static bool count_cb(void *user, uint32_t key, uint32_t node, uint32_t depth)
{
    (void)key;
    (void)node;
    (void)depth;
    (*(uint64_t *)user)++;
    return true;
}

static double seconds(clock_t t0)
{
    return (double)(clock() - t0) / CLOCKS_PER_SEC;
}

/* Enumerate the whole trie, then every one-symbol prefix (what a table
 * method does for the first code character), then look every key up. */
static void bench(const prime_dict_t *d)
{
    uint64_t n = 0;
    int rounds = 0;
    clock_t t0 = clock();
    do {
        prime_dict_predict(d, PRIME_DICT_ROOT, count_cb, &n);
        rounds++;
    } while (seconds(t0) < 1.0);
    double t = seconds(t0);
    printf("full enumeration: %.2f ms (%llu keys), %.1f ns/key\n", t * 1000 / rounds,
           (unsigned long long)(n / (uint64_t)rounds), t * 1e9 / (double)n);

    rounds = 0;
    t0 = clock();
    do {
        for (uint32_t l = 1; l <= d->alphabet_count; l++) {
            uint32_t node = prime_dict_step(d, PRIME_DICT_ROOT, prime_dict_symbol(d, l));
            if (node != PRIME_DICT_NODE_NONE)
                prime_dict_predict(d, node, count_cb, &n);
        }
        rounds++;
    } while (seconds(t0) < 1.0);
    t = seconds(t0);
    printf("one-symbol prefixes: %.3f ms per prefix on average\n",
           t * 1000 / rounds / d->alphabet_count);

    /* Spell every key from its terminal node, then look it up. */
    char path[PRIME_DICT_MAX_KEY_LEN * 4 + 1];
    uint64_t found = 0;
    rounds = 0;
    t0 = clock();
    do {
        for (uint32_t u = 0; u < d->unit_count; u++) {
            uint32_t key;
            if (!prime_dict_node_key(d, u, &key))
                continue;
            size_t len = prime_dict_node_path(d, u, path, sizeof(path));
            found += prime_dict_lookup(d, path, len, &key);
        }
        rounds++;
    } while (seconds(t0) < 1.0);
    t = seconds(t0);
    printf("spell + lookup every key: %.1f ns/key (%llu keys)\n", t * 1e9 / (double)found,
           (unsigned long long)(found / (uint64_t)rounds));
}

int main(int argc, char **argv)
{
    if (argc < 2)
        usage();
    const char *cmd = argv[1];
    if (!strcmp(cmd, "build"))
        return cmd_build(argc - 2, argv + 2);
    if (argc < 3)
        usage();

    prime_dict_t d;
    void *data = open_dict(argv[2], &d);
    if (!data)
        return 1;
    int rc = 0;
    if (!strcmp(cmd, "info")) {
        printf("kind %u, %u keys, %u entries, %u symbols, %u trie units, %u-byte links, "
               "max key %u, %zu bytes\n",
               d.kind, d.key_count, d.entry_count, d.alphabet_count, d.unit_count,
               d.link_size, d.max_key_len, d.size);
        fwrite(d.info, 1, d.info_size, stdout);
    } else if (!strcmp(cmd, "lookup")) {
        for (int i = 3; i < argc; i++) {
            uint32_t key;
            char kb[PRIME_DICT_MAX_KEY_LEN * 4 + 1];
            const char *k = key_arg(&d, argv[i], kb, sizeof(kb));
            if (prime_dict_lookup(&d, k, strlen(k), &key)) {
                printf("%s\n", argv[i]);
                print_entries(&d, key);
            } else {
                printf("%s: not found\n", argv[i]);
                rc = 1;
            }
        }
    } else if (!strcmp(cmd, "bench")) {
        bench(&d);
    } else if (!strcmp(cmd, "predict")) {
        predict_ctx_t c = { &d, argc > 4 ? atol(argv[4]) : 20 };
        char kb[PRIME_DICT_MAX_KEY_LEN * 4 + 1];
        const char *k = key_arg(&d, argv[3], kb, sizeof(kb));
        uint32_t node = prime_dict_walk(&d, PRIME_DICT_ROOT, k, strlen(k));
        if (node == PRIME_DICT_NODE_NONE || c.left <= 0)
            rc = 1;
        else
            prime_dict_predict(&d, node, predict_cb, &c);
    } else {
        usage();
    }
    free(data);
    return rc;
}
