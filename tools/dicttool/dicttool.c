/* SPDX-License-Identifier: MPL-2.0 */
/*
 * dicttool: build and inspect PRIME *.dict files (host tool).
 *
 *   dicttool build [-k table] -o OUT.dict IN.tsv
 *   dicttool info FILE.dict
 *   dicttool lookup FILE.dict KEY...
 *   dicttool predict FILE.dict PREFIX [LIMIT]
 *
 * IN.tsv is written by tools/dictgen/dictgen.py (format: dictbuild.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dictbuild.h"
#include "prime_dict.h"

static void usage(void)
{
    fprintf(stderr,
            "usage: dicttool build [-k table] -o OUT.dict IN.tsv\n"
            "       dicttool info FILE.dict\n"
            "       dicttool lookup FILE.dict KEY...\n"
            "       dicttool predict FILE.dict PREFIX [LIMIT]\n");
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

    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) {
            out = argv[++i];
        } else if (!strcmp(argv[i], "-k") && i + 1 < argc) {
            const char *k = argv[++i];
            if (!strcmp(k, "table"))
                kind = PRIME_DICT_KIND_TABLE;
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
    if (!out || !in)
        usage();

    size_t size;
    char *src = read_all(in, &size);
    if (!src)
        return 1;
    prime_dictbuild_t *b = prime_dictbuild_new(kind);
    void *data = NULL;
    size_t dsize = 0;
    int rc = 1;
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
            rc = 0;
        }
    }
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

static bool predict_cb(void *user, uint32_t key, uint32_t node, uint32_t depth)
{
    predict_ctx_t *c = user;
    char path[PRIME_DICT_MAX_KEY_LEN * 4 + 1];
    prime_dict_node_path(c->d, node, path, sizeof(path));
    printf("%s (+%u)\n", path, depth);
    print_entries(c->d, key);
    return --c->left > 0;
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
        printf("kind %u, %u keys, %u entries, %u symbols, %u trie units, max key %u, "
               "%zu bytes\n",
               d.kind, d.key_count, d.entry_count, d.alphabet_count, d.unit_count,
               d.max_key_len, d.size);
        fwrite(d.info, 1, d.info_size, stdout);
    } else if (!strcmp(cmd, "lookup")) {
        for (int i = 3; i < argc; i++) {
            uint32_t key;
            if (prime_dict_lookup(&d, argv[i], strlen(argv[i]), &key)) {
                printf("%s\n", argv[i]);
                print_entries(&d, key);
            } else {
                printf("%s: not found\n", argv[i]);
                rc = 1;
            }
        }
    } else if (!strcmp(cmd, "predict")) {
        predict_ctx_t c = { &d, argc > 4 ? atol(argv[4]) : 20 };
        uint32_t node = prime_dict_walk(&d, PRIME_DICT_ROOT, argv[3], strlen(argv[3]));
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
