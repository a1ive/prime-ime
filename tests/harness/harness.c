/* SPDX-License-Identifier: MPL-2.0 */
/*
 * prime_harness: drive the IME core with key sequences (plan.md §11, M1).
 *
 *   prime_harness --data DIR --method ID KEYS...     trace each key
 *   prime_harness --data DIR --method ID --cases FILE
 *
 * DIR is a data root laid out like EFI\PRIME\ (build/<preset>/stage).
 * The keymap is layouts/ansi.ini from DIR (or the built-in default) with
 * the [keymap.<platform>] overrides of --platform (default sdl).
 *
 * Key sequences: characters type themselves ("wq", "A" = Shift+a, " " =
 * Space); {Name} is a key or chord in keymap syntax ({Space}, {Enter},
 * {Esc}, {Backspace}, {F12}, {Shift+Left}, {PageDown}); "{{" types "{".
 *
 * The harness plays an editor: committed text and keys the IME does not
 * consume are applied to an output buffer (Backspace deletes, Enter adds a
 * newline).
 *
 * Case files, one case per line, each with a fresh context (IME on):
 *
 *   # comment
 *   KEYS -> OUTPUT
 *   KEYS -> OUTPUT | PREEDIT
 *   KEYS -> OUTPUT | PREEDIT | CAND1 CAND2 ...   (first candidates of the page)
 *   KEYS -> OUTPUT | PREEDIT | CANDIDATES | *0:2 2:5   (Japanese reading ranges, * = focus)
 *
 * Fields are separated by '|' and trimmed; an empty OUTPUT / PREEDIT means
 * "nothing".
 *
 * Directives change the engine for the cases that follow (contexts are
 * fresh, the engine and its learning are not):
 *
 *   @learning on | off      [ime] learning (in memory: nothing is saved)
 *   @private on | off       disable learning and personalization per context
 *   @hints on | off         compare numbered candidates and ~comments as in traces
 *   @forget                 clear what the method learned
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "prime.h"

#ifdef _WIN32
#include <windows.h>
#endif

static const char *g_root = ".";

/* -------------------------------------------------------------- host */

static void *h_alloc(void *u, size_t n)
{
    (void)u;
    return malloc(n);
}

static void h_free(void *u, void *p)
{
    (void)u;
    free(p);
}

static prime_status_t read_path(const char *full, void **data, size_t *size)
{
    FILE *f = fopen(full, "rb");
    if (!f)
        return PRIME_E_NOT_FOUND;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *p = malloc((size_t)n + 1);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        fclose(f);
        return PRIME_E_IO;
    }
    fclose(f);
    p[n] = '\0';
    *data = p;
    *size = (size_t)n;
    return PRIME_OK;
}

#ifdef PRIME_MOZC_ORACLE
#include "mozc_segmenter.inc"
static int check_mozc(const char *dict_path, const char *penalty_path)
{
    void *blob = NULL, *penalties = NULL;
    size_t size, bytes;
    prime_dict_t d;
    int rc = 1;
    if (read_path(dict_path, &blob, &size) != PRIME_OK ||
        read_path(penalty_path, &penalties, &bytes) != PRIME_OK ||
        prime_dict_open(&d, blob, size, PRIME_DICT_OPEN_VERIFY_CHECKSUM) != PRIME_OK ||
        d.pos_count != (unsigned)kLSize || d.pos_count != (unsigned)kRSize ||
        bytes != d.pos_count * 4u || memcmp(d.penalties, penalties, bytes))
        goto done;
    for (unsigned rid = 0; rid < d.pos_count; ++rid) {
        for (unsigned lid = 0; lid < d.pos_count; ++lid) {
            if (prime_dict_is_boundary(&d, rid, lid) != IsBoundaryInternal((uint16_t)rid, (uint16_t)lid)) {
                fprintf(stderr, "segmenter mismatch at rid=%u lid=%u\n", rid, lid);
                goto done;
            }
        }
    }
    printf("Matched %u boundary decisions and %u penalties\n", d.pos_count*d.pos_count, 2*d.pos_count);
    rc = 0;
done:
    free(blob);
    free(penalties);
    return rc;
}
#endif

static prime_status_t h_read(void *u, const char *path, void **data, size_t *size)
{
    char full[1024];
    (void)u;
    snprintf(full, sizeof(full), "%s/%s", g_root, path);
    return read_path(full, data, size);
}

static void h_free_file(void *u, void *p)
{
    (void)u;
    free(p);
}

static void h_log(void *u, const char *msg)
{
    (void)u;
    fprintf(stderr, "prime: %s\n", msg);
}

/* ------------------------------------------------------------ editor */

typedef struct {
    char text[4096];
    size_t len;
} editor_t;

static void ed_append(editor_t *ed, const char *s, size_t n)
{
    if (ed->len + n >= sizeof(ed->text))
        n = sizeof(ed->text) - 1 - ed->len;
    memcpy(ed->text + ed->len, s, n);
    ed->len += n;
    ed->text[ed->len] = '\0';
}

static void ed_key(editor_t *ed, const prime_key_event_t *ev)
{
    unsigned m = ev->mods;
    bool alt_blocks = (m & PRIME_MOD_ALT) && !(m & PRIME_MOD_ALTGR);
    if (ev->text >= 0x20 && ev->text != 0x7f && !(m & (PRIME_MOD_CTRL | PRIME_MOD_SUPER)) &&
        !alt_blocks) {
        char u[4];
        ed_append(ed, u, prime_utf8_encode(ev->text, u));
    } else if (ev->key == PRIME_KEY_BACKSPACE && ed->len) {
        ed->len -= prime_utf8_prev_len(ed->text, ed->len);
        ed->text[ed->len] = '\0';
    } else if (ev->key == PRIME_KEY_ENTER) {
        ed_append(ed, "\n", 1);
    }
}

/* -------------------------------------------------------- key parser */

/* Parse the next key of seq at *pos. Returns false at the end or on error. */
static bool next_key(const char *seq, size_t len, size_t *pos, prime_key_event_t *ev, bool *err)
{
    memset(ev, 0, sizeof(*ev));
    *err = false;
    if (*pos >= len)
        return false;
    if (seq[*pos] == '{' && !(*pos + 1 < len && seq[*pos + 1] == '{')) {
        const char *close = memchr(seq + *pos, '}', len - *pos);
        prime_key_binding_t b;
        if (!close ||
            prime_key_binding_parse(seq + *pos + 1, (size_t)(close - seq - *pos - 1), &b) !=
                PRIME_OK) {
            *err = true;
            return false;
        }
        *pos = (size_t)(close - seq) + 1;
        ev->key = b.key;
        ev->mods = b.mods;
        ev->code = b.code;
        if (b.key == PRIME_KEY_CHAR) {
            /* Shifted characters of the US layout, as SDL and firmware report. */
            static const char plain[] = "`1234567890-=[]\\;',./";
            static const char shifted[] = "~!@#$%^&*()_+{}|:\"<>?";
            const char *at = b.code < 0x80 ? strchr(plain, (int)b.code) : NULL;
            ev->text = b.code;
            if ((b.mods & PRIME_MOD_SHIFT) && b.code >= 'a' && b.code <= 'z')
                ev->text = b.code - 32;
            else if ((b.mods & PRIME_MOD_SHIFT) && b.code && at)
                ev->code = ev->text = (uint8_t)shifted[at - plain];
        } else if (b.key == PRIME_KEY_SPACE) {
            ev->text = ' ';
        }
        return true;
    }
    if (seq[*pos] == '{')
        (*pos)++; /* "{{" */
    uint32_t cp;
    *pos += prime_utf8_decode(seq + *pos, len - *pos, &cp);
    if (cp == ' ') {
        ev->key = PRIME_KEY_SPACE;
        ev->text = ' ';
    } else {
        ev->key = PRIME_KEY_CHAR;
        ev->text = cp;
        ev->code = cp;
        if (cp >= 'A' && cp <= 'Z') {
            ev->code = cp + 32;
            ev->mods = PRIME_MOD_SHIFT;
        }
    }
    return true;
}

/* ------------------------------------------------------------ driving */

typedef struct {
    prime_engine_t *engine;
    prime_keymap_t keymap;
    uint32_t method;
} harness_t;

static void page_text(prime_context_t *ctx, char *buf, size_t size, bool hints)
{
    prime_state_t st;
    prime_candidate_t cand[16];
    size_t n = 0;

    prime_context_get_state(ctx, &st);
    uint32_t count = prime_context_get_candidates(ctx, st.page_start, cand,
                                                  st.page_size < 16 ? st.page_size : 16);
    buf[0] = '\0';
    for (uint32_t i = 0; i < count; i++) {
        bool hl = st.page_start + i == st.highlight;
        int w;
        if (hints)
            w = snprintf(buf + n, size - n, "%s%u.%s%.*s%s%.*s", i ? " " : "", i + 1,
                         hl ? "*" : "", (int)cand[i].text_len, cand[i].text,
                         cand[i].comment_len ? "~" : "", (int)cand[i].comment_len,
                         cand[i].comment);
        else
            w = snprintf(buf + n, size - n, "%s%.*s", i ? " " : "", (int)cand[i].text_len,
                         cand[i].text);
        if (w < 0 || (size_t)w >= size - n)
            break;
        n += (size_t)w;
    }
}

static bool run_keys(harness_t *h, prime_context_t *ctx, const char *seq, size_t len,
                     editor_t *ed, bool trace)
{
    size_t pos = 0;
    prime_key_event_t ev;
    bool err;

    while (next_key(seq, len, &pos, &ev, &err)) {
        prime_keymap_apply(&h->keymap, &ev);
        uint32_t r;
        if (prime_context_process_key(ctx, &ev, &r) != PRIME_OK)
            return false;
        size_t clen;
        const char *commit = prime_context_peek_commit(ctx, &clen);
        if (clen)
            ed_append(ed, commit, clen);
        if (!(r & PRIME_RESULT_CONSUMED))
            ed_key(ed, &ev);
        if (trace) {
            char key[64], page[512];
            size_t plen;
            const char *pre = prime_context_preedit(ctx, &plen);
            prime_key_format(ev.key, ev.code, ev.mods, key, sizeof(key));
            page_text(ctx, page, sizeof(page), true);
            printf("%-12s %-10s %c%c%c  preedit [%.*s]  %s\n", key,
                   prime_action_name(ev.action), r & PRIME_RESULT_CONSUMED ? 'C' : '-',
                   r & PRIME_RESULT_COMMIT ? 'T' : '-', r & PRIME_RESULT_UPDATE ? 'U' : '-',
                   (int)plen, pre, page);
            if (clen)
                printf("             commit \"%.*s\"\n", (int)clen, commit);
        }
        prime_context_consume_commit(ctx, clen);
    }
    if (err) {
        fprintf(stderr, "bad key at offset %zu in \"%.*s\"\n", pos, (int)len, seq);
        return false;
    }
    return true;
}

static prime_context_t *new_context(harness_t *h)
{
    prime_context_t *ctx;
    if (prime_context_create(h->engine, &ctx) != PRIME_OK)
        return NULL;
    prime_context_set_method(ctx, h->method);
    prime_context_set_enabled(ctx, true, NULL);
    return ctx;
}

static void trim(const char **s, size_t *n)
{
    while (*n && (**s == ' ' || **s == '\t')) {
        (*s)++;
        (*n)--;
    }
    while (*n && ((*s)[*n - 1] == ' ' || (*s)[*n - 1] == '\t' || (*s)[*n - 1] == '\r'))
        (*n)--;
}

static const char *find(const char *s, size_t n, const char *needle)
{
    size_t k = strlen(needle);
    for (size_t i = 0; i + k <= n; i++) {
        if (memcmp(s + i, needle, k) == 0)
            return s + i;
    }
    return NULL;
}

static bool eq(const char *a, size_t an, const char *b)
{
    return an == strlen(b) && memcmp(a, b, an) == 0;
}

static void reading_ranges(prime_context_t *ctx, char *buf, size_t size)
{
    prime_segment_t seg[PRIME_MAX_SEGMENTS];
    prime_reading_range_t ranges[PRIME_MAX_SEGMENTS];
    uint32_t n = PRIME_MAX_SEGMENTS, nseg = PRIME_MAX_SEGMENTS;
    if (prime_context_get_reading_ranges(ctx, ranges, &n) != PRIME_OK ||
        prime_context_get_segments(ctx, seg, &nseg) != PRIME_OK || nseg != n)
        n = 0;
    size_t pos = 0;
    buf[0] = 0;
    for (uint32_t i = 0; i < n; ++i) {
        int w = snprintf(buf + pos, size-pos, "%s%s%u:%u", i ? " " : "",
                         seg[i].status == PRIME_SEGMENT_FOCUSED ? "*" : "",
                         ranges[i].begin, ranges[i].end);
        if (w < 0 || (size_t)w >= size-pos)
            break;
        pos += (size_t)w;
    }
}

static int run_cases(harness_t *h, const char *path)
{
    void *data;
    size_t size;
    if (read_path(path, &data, &size) != PRIME_OK) {
        fprintf(stderr, "cannot read %s\n", path);
        return 2;
    }

    const char *text = data;
    size_t pos = 0;
    unsigned line = 0, cases = 0, failures = 0;
    bool private_input = false, hints = false;
    while (pos < size) {
        const char *l = text + pos;
        const char *nl = memchr(l, '\n', size - pos);
        size_t ll = nl ? (size_t)(nl - l) : size - pos;
        pos += ll + 1;
        line++;
        trim(&l, &ll);
        if (!ll || l[0] == '#')
            continue;
        if (l[0] == '@') {
            if (eq(l, ll, "@learning on")) {
                prime_engine_set_learning(h->engine, true);
            } else if (eq(l, ll, "@learning off")) {
                prime_engine_set_learning(h->engine, false);
            } else if (eq(l, ll, "@private on")) {
                private_input = true;
            } else if (eq(l, ll, "@private off")) {
                private_input = false;
            } else if (eq(l, ll, "@hints on")) {
                hints = true;
            } else if (eq(l, ll, "@hints off")) {
                hints = false;
            } else if (eq(l, ll, "@forget")) {
                prime_engine_clear_user(h->engine, h->method);
            } else {
                fprintf(stderr, "%s:%u: unknown directive\n", path, line);
                failures++;
            }
            continue;
        }

        const char *arrow = find(l, ll, " -> ");
        if (!arrow) {
            fprintf(stderr, "%s:%u: missing ' -> '\n", path, line);
            failures++;
            continue;
        }
        const char *keys = l;
        size_t klen = (size_t)(arrow - l);
        const char *f[4] = { arrow + 4 };
        size_t fl[4] = { 0 };
        int nf = 1;
        const char *end = l + ll;
        for (const char *p = f[0];; p++) {
            if (p == end || (*p == '|' && nf < 4)) {
                fl[nf - 1] = (size_t)(p - f[nf - 1]);
                if (p == end)
                    break;
                f[nf++] = p + 1;
            }
        }
        for (int i = 0; i < nf; i++)
            trim(&f[i], &fl[i]);
        trim(&keys, &klen);

        prime_context_t *ctx = new_context(h);
        if (ctx)
            prime_context_set_private(ctx, private_input);
        editor_t ed = { { 0 }, 0 };
        cases++;
        if (!ctx || !run_keys(h, ctx, keys, klen, &ed, false)) {
            fprintf(stderr, "%s:%u: error\n", path, line);
            failures++;
            prime_context_destroy(ctx);
            continue;
        }
        size_t plen;
        const char *pre = prime_context_preedit(ctx, &plen);
        char page[1024];
        page_text(ctx, page, sizeof(page), hints);

        bool ok = eq(f[0], fl[0], ed.text) || (fl[0] == 0 && ed.len == 0);
        if (nf >= 2)
            ok &= plen == fl[1] && memcmp(pre, f[1], plen) == 0;
        if (nf >= 3)
            ok &= strncmp(page, f[2], fl[2]) == 0 &&
                  (page[fl[2]] == '\0' || page[fl[2]] == ' ');
        if (nf == 4) {
            char ranges[2048];
            reading_ranges(ctx, ranges, sizeof(ranges));
            if (!eq(f[3], fl[3], ranges)) {
                fprintf(stderr, "%s:%u: ranges [%s], expected [%.*s]\n", path, line,
                        ranges, (int)fl[3], f[3]);
                ok = false;
            }
        }
        if (!ok) {
            failures++;
            fprintf(stderr, "%s:%u: %.*s\n  got:  %s | %.*s | %s\n  want: %.*s | %.*s | %.*s\n",
                    path, line, (int)klen, keys, ed.text, (int)plen, pre, page, (int)fl[0],
                    f[0] ? f[0] : "", (int)fl[1], f[1] ? f[1] : "", (int)fl[2],
                    f[2] ? f[2] : "");
        }
        prime_context_destroy(ctx);
    }
    free(data);
    printf("%s: %u cases, %u failures\n", path, cases, failures);
    return failures ? 1 : 0;
}

/* Read UTF-8 readings, one per line, and emit top text and reading ranges.
 * Exercise the same key dispatch, converter and state getters as the editor. */
static int evaluate(harness_t *h)
{
    char line[2048];
    while (fgets(line, sizeof(line), stdin)) {
        size_t len = strcspn(line, "\r\n");
        editor_t ed = {0};
        prime_context_t *ctx = new_context(h);
        if (!ctx)
            return 1;
        bool ok = run_keys(h, ctx, line, len, &ed, false) &&
                  run_keys(h, ctx, "{Space}", 7, &ed, false);
        prime_state_t st;
        prime_context_get_state(ctx, &st);
        if (!ok || !st.candidate_count || ed.len) {
            prime_context_destroy(ctx);
            return 1;
        }
        size_t size;
        const char *pre = prime_context_preedit(ctx, &size);
        char ranges[2048];
        reading_ranges(ctx, ranges, sizeof(ranges));
        printf("%.*s\t%s\n", (int)size, pre, ranges);
        prime_context_destroy(ctx);
    }
    return ferror(stdin) ? 1 : 0;
}

static void usage(void)
{
    fprintf(stderr, "usage: prime_harness --data DIR [--method ID] [--platform sdl|uefi]\n"
                    "                     (--cases FILE | --eval-dict FILE | KEYS...)\n");
    exit(2);
}

int main(int argc, char **argv)
{
    const char *method = NULL, *platform = "sdl", *cases = NULL;
    int first_keys = argc;
#ifdef PRIME_MOZC_ORACLE
    if (argc == 4 && !strcmp(argv[1], "--check-mozc"))
        return check_mozc(argv[2], argv[3]);
#endif
    const char *eval_dict = NULL;
    void *eval_data = NULL;

#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc)
            g_root = argv[++i];
        else if (!strcmp(argv[i], "--method") && i + 1 < argc)
            method = argv[++i];
        else if (!strcmp(argv[i], "--platform") && i + 1 < argc)
            platform = argv[++i];
        else if (!strcmp(argv[i], "--eval-dict") && i + 1 < argc)
            eval_dict = argv[++i];
        else if (!strcmp(argv[i], "--cases") && i + 1 < argc)
            cases = argv[++i];
        else if (argv[i][0] == '-' && argv[i][1] == '-')
            usage();
        else {
            first_keys = i;
            break;
        }
    }
    if (!eval_dict && !cases && first_keys == argc)
        usage();

    harness_t h;
    memset(&h, 0, sizeof(h));
    prime_host_t host = { NULL, h_alloc, h_free, h_read, h_free_file, h_log };
    if (prime_engine_create(&host, &h.engine) != PRIME_OK)
        return 1;

    void *data;
    size_t size;
    prime_keymap_init(&h.keymap);
    if (h_read(NULL, "layouts/ansi.ini", &data, &size) == PRIME_OK) {
        prime_keymap_load_ini(&h.keymap, data, size, platform);
        free(data);
    } else {
        prime_keymap_load_default(&h.keymap, platform);
    }

    clock_t t0 = clock();
    if (eval_dict) {
        size_t dict_size;
        if (read_path(eval_dict, &eval_data, &dict_size) != PRIME_OK ||
            h_read(NULL, "methods/japanese.ini", &data, &size) != PRIME_OK ||
            prime_engine_add_method(h.engine, data, size, eval_data, dict_size) != PRIME_OK)
            return 1;
        free(data);
    } else if (method) {
        if (prime_engine_load_method(h.engine, method) != PRIME_OK)
            return 1;
    } else if (h_read(NULL, "prime.ini", &data, &size) == PRIME_OK) {
        prime_engine_load_config(h.engine, data, size);
        free(data);
    }
    if (prime_engine_method_count(h.engine) == 0) {
        fprintf(stderr, "no input method loaded\n");
        return 1;
    }
    h.method = method ? prime_engine_find_method(h.engine, method) : 0;
    if (prime_engine_open_method(h.engine, h.method) != PRIME_OK) {
        fprintf(stderr, "cannot open input method\n");
        return 1;
    }
    prime_method_info_t info;
    prime_engine_method_info(h.engine, h.method, &info);
    fprintf(stderr, "method %s (%s, engine %s) loaded in %ld ms\n", info.id, info.name,
            info.engine, (long)((clock() - t0) * 1000 / CLOCKS_PER_SEC));

    int rc = 0;
    if (eval_dict) {
        rc = evaluate(&h);
    } else if (cases) {
        rc = run_cases(&h, cases);
    } else {
        for (int i = first_keys; i < argc; i++) {
            prime_context_t *ctx = new_context(&h);
            editor_t ed = { { 0 }, 0 };
            printf("== %s\n", argv[i]);
            if (!ctx || !run_keys(&h, ctx, argv[i], strlen(argv[i]), &ed, true))
                rc = 1;
            printf("output \"%s\"\n", ed.text);
            prime_context_destroy(ctx);
        }
    }
    if (prime_engine_destroy(h.engine) != PRIME_OK)
        rc = 1;
    free(eval_data);
    return rc;
}
