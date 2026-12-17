/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Host tests of EFI_PRIME_PROTOCOL (protocol/service.c) and the client
 * (protocol/client.c): the ABI contract of prime_protocol.h, and the client
 * against a direct context on the same random key sequences.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dictbuild.h"
#include "prime.h"
#include "prime_client.h"
#include "prime_service.h"
#include "test.h"

#define S(lit) lit, strlen(lit)

static const char table_tsv[] = "#! name = pt\n"
                                "a\t工\t100\na\t戈\t200\naa\t式\t300\nab\t节\t400\n"
                                "abc\t基\t500\nabcd\t功\t600\nabcd\t攻\t650\nb\t了\t10\n"
                                "b\t子\t20\nbn\t子\t20\nc\t以\t30\nca\t发\t40\n";
static const char table_ini[] = "[method]\nid = pt\nname = 表\nlanguage = zh_CN\n"
                                "indicator = T\nengine = table\npage_size = 3\n"
                                "dictionary = dict/pt.dict\n"
                                "[table]\nmax_code_length = 4\npage_prev_keys = -\n"
                                "page_next_keys = =\n[punct]\n, = ，\n. = 。\n";
static const char py_tsv[] = "#! name = pp\n"
                             "zhong\t中\t1000\nzhong\t种\t1500\nguo\t国\t1200\nguo\t过\t1100\n"
                             "zhong guo\t中国\t1500\nren\t人\t900\nni\t你\t800\nhao\t好\t900\n"
                             "ni hao\t你好\t1200\nxi\t西\t1300\nan\t安\t1300\nxian\t先\t1200\n"
                             "xi an\t西安\t2000\n";
static const char py_ini[] = "[method]\nid = pp\nname = 拼\nengine = phonetic\npage_size = 3\n"
                             "dictionary = dict/pp.dict\n[punct]\n, = ，\n";
static const char prime_ini[] = "[ime]\nmethods = pt, pp\nenabled = false\n";

static void *g_dicts[2];
static size_t g_dict_size[2];
static int g_allocs, g_fail_after = -1;

static void *h_alloc(void *u, size_t n)
{
    (void)u;
    if (g_fail_after == 0) {
        g_fail_after = -1;
        return NULL;
    }
    if (g_fail_after > 0)
        g_fail_after--;
    g_allocs++;
    return malloc(n);
}

static void h_free(void *u, void *p)
{
    (void)u;
    g_allocs--;
    free(p);
}

static prime_status_t h_read(void *u, const char *path, void **data, size_t *size)
{
    const void *src = NULL;
    size_t n = 0;
    (void)u;
    if (!strcmp(path, "methods/pt.ini")) {
        src = table_ini;
        n = strlen(table_ini);
    } else if (!strcmp(path, "methods/pp.ini")) {
        src = py_ini;
        n = strlen(py_ini);
    } else if (!strcmp(path, "dict/pt.dict")) {
        src = g_dicts[0];
        n = g_dict_size[0];
    } else if (!strcmp(path, "dict/pp.dict")) {
        src = g_dicts[1];
        n = g_dict_size[1];
    } else {
        return PRIME_E_NOT_FOUND;
    }
    void *p = malloc(n + 1);
    memcpy(p, src, n);
    *data = p;
    *size = n;
    return PRIME_OK;
}

static void h_free_file(void *u, void *p)
{
    (void)u;
    free(p);
}

static int g_writes;
static prime_status_t h_write(void *u, const char *path, const void *data, size_t size)
{
    (void)u;
    (void)path;
    (void)data;
    (void)size;
    g_writes++;
    return PRIME_OK;
}

static uint32_t g_now;
static uint32_t h_ticks(void *u)
{
    (void)u;
    return g_now;
}

static void *build(int kind, const char *tsv, size_t *size)
{
    prime_dictbuild_t *b = prime_dictbuild_new(kind);
    void *data = NULL;
    *size = 0;
    if (prime_dictbuild_load(b, tsv, strlen(tsv), "t") == 0)
        prime_dictbuild_finish(b, &data, size);
    prime_dictbuild_free(b);
    return data;
}

static EFI_PRIME_KEY_EVENT key_of(const prime_keymap_t *km, uint16_t key, uint32_t ch)
{
    prime_key_event_t ev = { 0 };
    ev.key = key;
    ev.code = ch;
    ev.text = key == PRIME_KEY_CHAR ? ch : key == PRIME_KEY_SPACE ? ' ' : 0;
    prime_keymap_apply(km, &ev);
    EFI_PRIME_KEY_EVENT k = { sizeof(k), ev.key, ev.mods, ev.code, ev.text, ev.action, ev.flags };
    return k;
}

/* ------------------------------------------------------------ contract */

static void test_contract(prime_engine_t *e, const prime_keymap_t *km)
{
    prime_service_host_t sh = { NULL, h_alloc, h_free, h_ticks };
    prime_service_t *svc;
    CHECK(prime_service_create(e, &sh, &svc) == PRIME_OK);
    EFI_PRIME_PROTOCOL *p = prime_service_protocol(svc);
    CHECK(p->Revision == EFI_PRIME_PROTOCOL_REVISION && p->Size == sizeof(*p));

    /* EnumMethods: size query, all or nothing, alignment. */
    UINTN size = 0;
    CHECK(p->EnumMethods(p, &size, NULL) == EFI_BUFFER_TOO_SMALL && size > 16);
    UINT32 buf[256];
    UINTN need = size;
    size = need - 1;
    memset(buf, 0xaa, sizeof(buf));
    CHECK(p->EnumMethods(p, &size, buf) == EFI_BUFFER_TOO_SMALL && size == need);
    CHECK(buf[0] == 0xaaaaaaaa);
    size = sizeof(buf);
    CHECK(p->EnumMethods(p, &size, (UINT8 *)buf + 1) == EFI_INVALID_PARAMETER);
    size = sizeof(buf);
    CHECK(p->EnumMethods(p, &size, buf) == EFI_SUCCESS && size == need);
    const EFI_PRIME_LIST *h = (const EFI_PRIME_LIST *)buf;
    CHECK(h->Size == 16 && h->Count == 2 && h->Total == 2 &&
          h->EntrySize == sizeof(EFI_PRIME_METHOD_INFO));
    const EFI_PRIME_METHOD_INFO *m = (const EFI_PRIME_METHOD_INFO *)((UINT8 *)buf + h->Size);
    CHECK(m[0].Id.Length == 2 && !memcmp((char *)buf + m[0].Id.Offset, "pt", 2));
    CHECK(m[0].Name.Length == 3 && !memcmp((char *)buf + m[0].Name.Offset, "表", 3));
    CHECK(m[1].Engine.Length == 8 && !memcmp((char *)buf + m[1].Engine.Offset, "phonetic", 8));

    /* Contexts. */
    EFI_PRIME_CONTEXT c = NULL, c2 = NULL;
    CHECK(p->CreateContext(p, NULL) == EFI_INVALID_PARAMETER);
    CHECK(p->CreateContext(p, &c) == EFI_SUCCESS && c);
    CHECK(p->CreateContext(p, &c2) == EFI_SUCCESS && c2 != c);
    CHECK(prime_service_context_count(svc) == 2);

    EFI_PRIME_STATE st;
    memset(&st, 0, sizeof(st));
    st.Size = sizeof(st) - 4;
    CHECK(p->GetState(p, c, &st) == EFI_INVALID_PARAMETER);
    struct {
        EFI_PRIME_STATE s;
        UINT32 later[2];
    } big;
    memset(&big, 0x55, sizeof(big));
    big.s.Size = sizeof(big);
    CHECK(p->GetState(p, c, &big.s) == EFI_SUCCESS && big.s.Size == sizeof(EFI_PRIME_STATE));
    CHECK(big.later[0] == 0x55555555); /* nothing past what the driver knows */
    CHECK(big.s.Flags == EFI_PRIME_STATE_HAS_PUNCT && big.s.Method == 0 && big.s.PageSize == 3);

    UINT32 r = 77;
    CHECK(p->SetEnabled(p, c, TRUE, &r) == EFI_SUCCESS && r == EFI_PRIME_RESULT_STATE);
    EFI_PRIME_KEY_EVENT k = key_of(km, PRIME_KEY_CHAR, 'a');
    EFI_PRIME_KEY_EVENT bad = k;
    bad.Size = 8;
    r = 77;
    CHECK(p->ProcessKey(p, c, &bad, &r) == EFI_INVALID_PARAMETER && r == 0);
    bad = k;
    bad.Key = EFI_PRIME_KEY_MODIFIER + 1;
    CHECK(p->ProcessKey(p, c, &bad, NULL) == EFI_INVALID_PARAMETER);
    bad = k;
    bad.Action = EFI_PRIME_ACTION_PUNCT_TOGGLE + 1;
    CHECK(p->ProcessKey(p, c, &bad, NULL) == EFI_INVALID_PARAMETER);
    CHECK(p->ProcessKey(p, c, &k, &r) == EFI_SUCCESS &&
          r == (EFI_PRIME_RESULT_CONSUMED | EFI_PRIME_RESULT_UPDATE));

    /* Switching punctuation leaves both the preedit and other contexts alone. */
    EFI_PRIME_KEY_EVENT toggle = key_of(km, PRIME_KEY_CHAR, '.');
    toggle.Action = EFI_PRIME_ACTION_PUNCT_TOGGLE;
    CHECK(p->ProcessKey(p, c, &toggle, &r) == EFI_SUCCESS &&
          r == (EFI_PRIME_RESULT_CONSUMED | EFI_PRIME_RESULT_STATE));
    st.Size = sizeof(st);
    CHECK(p->GetState(p, c, &st) == EFI_SUCCESS && (st.Flags & EFI_PRIME_STATE_ASCII_PUNCT));
    CHECK(p->GetState(p, c2, &st) == EFI_SUCCESS && !(st.Flags & EFI_PRIME_STATE_ASCII_PUNCT));
    CHECK(p->ProcessKey(p, c, &toggle, &r) == EFI_SUCCESS);

    /* Preedit and segments. */
    CHAR8 text[64];
    size = 0;
    CHECK(p->GetPreedit(p, c, &size, NULL) == EFI_BUFFER_TOO_SMALL && size == 1);
    size = sizeof(text);
    CHECK(p->GetPreedit(p, c, &size, text) == EFI_SUCCESS && size == 1 && text[0] == 'a');
    size = 0;
    CHECK(p->GetPreedit(p, c2, &size, NULL) == EFI_SUCCESS && size == 0); /* other context */
    size = sizeof(buf);
    CHECK(p->GetSegments(p, c, &size, buf) == EFI_SUCCESS && size == 16 + 20);
    const EFI_PRIME_SEGMENT *sg = (const EFI_PRIME_SEGMENT *)((UINT8 *)buf + 16);
    CHECK(h->Count == 1 && sg->Start == 0 && sg->Length == 1 &&
          sg->Status == EFI_PRIME_SEGMENT_INPUT && sg->ReadingEnd == 0);

    /* Candidates: pages, totals, all or nothing. */
    size = sizeof(buf);
    CHECK(p->GetCandidates(p, c, 0, 3, &size, buf) == EFI_SUCCESS);
    CHECK(h->Count == 3 && h->Total == 7 && h->EntrySize == sizeof(EFI_PRIME_CANDIDATE));
    const EFI_PRIME_CANDIDATE *cd = (const EFI_PRIME_CANDIDATE *)((UINT8 *)buf + 16);
    CHECK(cd[0].Text.Length == 3 && !memcmp((char *)buf + cd[0].Text.Offset, "工", 3));
    CHECK(cd[0].Comment.Length == 0);
    CHECK(cd[2].Comment.Length == 1 && ((char *)buf)[cd[2].Comment.Offset] == 'a');
    need = size;
    size = need - 1;
    CHECK(p->GetCandidates(p, c, 0, 3, &size, buf) == EFI_BUFFER_TOO_SMALL && size == need);
    size = sizeof(buf);
    CHECK(p->GetCandidates(p, c, 0, 1000, &size, buf) == EFI_SUCCESS && h->Count == 7);
    size = sizeof(buf);
    CHECK(p->GetCandidates(p, c, 7, 3, &size, buf) == EFI_SUCCESS && h->Count == 0 &&
          h->Total == 7 && size == 16);
    size = sizeof(buf);
    CHECK(p->GetCandidates(p, c, 0xffffffff, 3, &size, buf) == EFI_SUCCESS && h->Count == 0);

    /* Selecting commits; TakeCommit takes it exactly once. */
    r = 77;
    CHECK(p->HighlightCandidate(p, c, 7, &r) == EFI_NOT_FOUND && r == 0);
    CHECK(p->HighlightCandidate(p, c, 1, &r) == EFI_SUCCESS && r == EFI_PRIME_RESULT_UPDATE);
    CHECK(p->SelectCandidate(p, c, 1, &r) == EFI_SUCCESS && (r & EFI_PRIME_RESULT_COMMIT));
    memset(&st, 0, sizeof(st));
    st.Size = sizeof(st);
    CHECK(p->GetState(p, c, &st) == EFI_SUCCESS && st.CommitPending == 3 &&
          !(st.Flags & EFI_PRIME_STATE_COMPOSING));
    size = 2;
    CHECK(p->TakeCommit(p, c, &size, text) == EFI_BUFFER_TOO_SMALL && size == 3);
    size = sizeof(text);
    CHECK(p->TakeCommit(p, c, &size, text) == EFI_SUCCESS && size == 3 &&
          !memcmp(text, "戈", 3));
    size = sizeof(text);
    CHECK(p->TakeCommit(p, c, &size, text) == EFI_SUCCESS && size == 0);

    /* Commit, Reset, ResizeSegment, SetMethod. */
    p->ProcessKey(p, c, &k, NULL);
    CHECK(p->ResizeSegment(p, c, 1, &r) == EFI_SUCCESS && r == 0);
    CHECK(p->Reset(p, c, &r) == EFI_SUCCESS && r == EFI_PRIME_RESULT_UPDATE);
    p->ProcessKey(p, c, &k, NULL);
    CHECK(p->Commit(p, c, &r) == EFI_SUCCESS && (r & EFI_PRIME_RESULT_COMMIT));
    size = sizeof(text);
    CHECK(p->TakeCommit(p, c, &size, text) == EFI_SUCCESS && size == 1 && text[0] == 'a');
    p->ProcessKey(p, c, &k, NULL);
    CHECK(p->SetMethod(p, c, 1, &r) == EFI_SUCCESS &&
          r == (EFI_PRIME_RESULT_STATE | EFI_PRIME_RESULT_UPDATE));
    CHECK(p->SetMethod(p, c, 9, &r) == EFI_NOT_FOUND && r == 0);
    CHECK(p->GetState(p, c, &st) == EFI_SUCCESS && st.Method == 1 && !st.PreeditLength);

    /* Stale and foreign handles. */
    EFI_PRIME_PROTOCOL fake = *p;
    CHECK(fake.ProcessKey(&fake, c, &k, NULL) == EFI_INVALID_PARAMETER);
    CHECK(p->ProcessKey(p, (EFI_PRIME_CONTEXT)&fake, &k, NULL) == EFI_INVALID_PARAMETER);
    CHECK(p->DestroyContext(p, c2) == EFI_SUCCESS);
    CHECK(p->DestroyContext(p, c2) == EFI_INVALID_PARAMETER);
    CHECK(p->GetState(p, c2, &st) == EFI_INVALID_PARAMETER);
    EFI_PRIME_CONTEXT replacement = NULL;
    CHECK(p->CreateContext(p, &replacement) == EFI_SUCCESS);
    CHECK(replacement != c2 && p->DestroyContext(p, c2) == EFI_INVALID_PARAMETER);
    CHECK(p->DestroyContext(p, replacement) == EFI_SUCCESS);
    CHECK(prime_service_destroy(svc) == PRIME_E_BUSY); /* unload refused */

    /* Out of memory: the error, the context unchanged, then a retry. */
    p->SetMethod(p, c, 1, NULL);
    EFI_PRIME_KEY_EVENT keys[5] = { key_of(km, PRIME_KEY_CHAR, 'n'),
                                    key_of(km, PRIME_KEY_CHAR, 'i'),
                                    key_of(km, PRIME_KEY_CHAR, 'h'),
                                    key_of(km, PRIME_KEY_CHAR, 'a'),
                                    key_of(km, PRIME_KEY_CHAR, 'o') };
    bool oom = false;
    for (int i = 0; i < 5; i++) {
        CHAR8 before[64];
        UINTN before_size = sizeof(before);
        p->GetPreedit(p, c, &before_size, before);
        for (int at = 0;; at++) {
            g_fail_after = at;
            EFI_STATUS s = p->ProcessKey(p, c, &keys[i], &r);
            bool reached = g_fail_after == -1;
            g_fail_after = -1;
            if (s == EFI_OUT_OF_RESOURCES) {
                oom = true;
                CHECK(r == 0);
                size = sizeof(text);
                CHECK(p->GetPreedit(p, c, &size, text) == EFI_SUCCESS &&
                      size == before_size && !memcmp(text, before, size));
                continue;
            }
            CHECK(s == EFI_SUCCESS);
            if (!reached)
                break;
            /* Recovered from the failure: undo the key to try the next count. */
            EFI_PRIME_KEY_EVENT bs = key_of(km, PRIME_KEY_BACKSPACE, 0);
            p->ProcessKey(p, c, &bs, NULL);
        }
    }
    CHECK(oom);
    size = sizeof(text);
    CHECK(p->GetPreedit(p, c, &size, text) == EFI_SUCCESS && size == 6 &&
          !memcmp(text, "ni hao", 6));

    /* User dictionaries: saved by the throttle, and when the last context
     * is destroyed. */
    prime_engine_set_learning(e, true);
    g_writes = 0;
    g_now = 1000;
    size = sizeof(buf);
    CHECK(p->SelectCandidate(p, c, 1, &r) == EFI_SUCCESS); /* a word: learned */
    CHECK(prime_engine_user_dirty(e) && g_writes == 0);
    g_now = 1000 + 30000;
    p->Reset(p, c, NULL);
    CHECK(g_writes == 1 && !prime_engine_user_dirty(e));
    EFI_PRIME_KEY_EVENT guo[3] = { key_of(km, PRIME_KEY_CHAR, 'g'), key_of(km, PRIME_KEY_CHAR, 'u'),
                                   key_of(km, PRIME_KEY_CHAR, 'o') };
    for (int i = 0; i < 3; i++)
        p->ProcessKey(p, c, &guo[i], NULL);
    CHECK(p->SelectCandidate(p, c, 1, &r) == EFI_SUCCESS); /* 国 over 过 */
    CHECK(prime_engine_user_dirty(e) && g_writes == 1);
    CHECK(p->DestroyContext(p, c) == EFI_SUCCESS);
    CHECK(g_writes == 2 && !prime_engine_user_dirty(e));
    prime_engine_set_learning(e, false);

    /* ExitBootServices: everything fails, nothing is freed. */
    CHECK(p->CreateContext(p, &c) == EFI_SUCCESS);
    prime_service_shutdown(svc);
    size = 0;
    CHECK(p->EnumMethods(p, &size, NULL) == EFI_UNSUPPORTED);
    CHECK(p->ProcessKey(p, c, &k, NULL) == EFI_UNSUPPORTED);
    CHECK(p->DestroyContext(p, c) == EFI_UNSUPPORTED);
    CHECK(prime_service_destroy(svc) == PRIME_OK); /* frees the context too */
}

/* ------------------------------------------------- client vs direct */

typedef struct {
    char text[2048];
    size_t len;
} out_t;

static void out_add(out_t *o, const char *s, size_t n)
{
    if (o->len + n < sizeof(o->text)) {
        memcpy(o->text + o->len, s, n);
        o->len += n;
    }
}

/* Everything observable, through the direct API. */
static void observe_direct(prime_context_t *ctx, out_t *o)
{
    char b[256];
    prime_state_t st;
    size_t n;
    o->len = 0;
    prime_context_get_state(ctx, &st);
    out_add(o, st.has_punct ? (st.ascii_punct ? "A" : "C") : "-", 1);
    out_add(o, b, (size_t)snprintf(b, sizeof(b), "%d%d m%u n%u ps%u s%u h%u sc%u f%u c%u p%zu|",
                                   st.enabled, st.composing, st.method, st.candidate_count,
                                   st.page_size, st.page_start, st.highlight, st.segment_count,
                                   st.focus_segment, st.cursor, st.commit_pending));
    const char *s = prime_context_preedit(ctx, &n);
    out_add(o, s, n);
    prime_segment_t seg[PRIME_MAX_SEGMENTS];
    uint32_t ns = PRIME_MAX_SEGMENTS;
    prime_context_get_segments(ctx, seg, &ns);
    for (uint32_t i = 0; i < ns; i++)
        out_add(o, b, (size_t)snprintf(b, sizeof(b), "|%u+%u/%u", seg[i].start, seg[i].length,
                                       seg[i].status));
    prime_candidate_t c[16];
    uint32_t k = prime_context_get_candidates(ctx, st.page_start, c, 16);
    for (uint32_t i = 0; i < k; i++) {
        out_add(o, "|", 1);
        out_add(o, c[i].text, c[i].text_len);
        out_add(o, "~", 1);
        out_add(o, c[i].comment, c[i].comment_len);
    }
}

static void observe_client(prime_client_t *cl, out_t *o)
{
    char b[256];
    prime_state_t st;
    size_t n;
    o->len = 0;
    prime_client_get_state(cl, &st);
    out_add(o, st.has_punct ? (st.ascii_punct ? "A" : "C") : "-", 1);
    out_add(o, b, (size_t)snprintf(b, sizeof(b), "%d%d m%u n%u ps%u s%u h%u sc%u f%u c%u p%zu|",
                                   st.enabled, st.composing, st.method, st.candidate_count,
                                   st.page_size, st.page_start, st.highlight, st.segment_count,
                                   st.focus_segment, st.cursor, st.commit_pending));
    const char *s = prime_client_preedit(cl, &n);
    out_add(o, s, n);
    prime_segment_t seg[PRIME_MAX_SEGMENTS];
    uint32_t ns = PRIME_MAX_SEGMENTS;
    prime_client_get_segments(cl, seg, &ns);
    for (uint32_t i = 0; i < ns; i++)
        out_add(o, b, (size_t)snprintf(b, sizeof(b), "|%u+%u/%u", seg[i].start, seg[i].length,
                                       seg[i].status));
    prime_candidate_t c[16];
    uint32_t k = prime_client_get_candidates(cl, st.page_start, c, 16);
    for (uint32_t i = 0; i < k; i++) {
        out_add(o, "|", 1);
        out_add(o, c[i].text, c[i].text_len);
        out_add(o, "~", 1);
        out_add(o, c[i].comment, c[i].comment_len);
    }
}

static void test_client(const prime_keymap_t *km)
{
    prime_host_t host = { NULL, h_alloc, h_free, h_read, h_free_file, NULL, h_write };
    prime_client_config_t cfg = { host, prime_ini, strlen(prime_ini), NULL, NULL, NULL };
    prime_client_t *cl;
    prime_engine_t *e;
    prime_context_t *ctx;

    CHECK(prime_client_open(&cfg, &cl) == PRIME_OK);
    CHECK(prime_client_mode(cl) == PRIME_CLIENT_STATIC);
    CHECK(prime_client_method_count(cl) == 2);
    prime_method_info_t mi;
    CHECK(prime_client_method_info(cl, 1, &mi) == PRIME_OK);
    CHECK_STR(mi.id, "pp");
    CHECK_STR(mi.name, "拼");
    CHECK_STR(mi.engine, "phonetic");
    CHECK(prime_client_method_info(cl, 2, &mi) == PRIME_E_NOT_FOUND);

    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    prime_engine_load_config(e, prime_ini, strlen(prime_ini));
    CHECK(prime_context_create(e, &ctx) == PRIME_OK);

    /* Random keys through both; compare everything after every key. */
    static const char letters[] = "abcnzhongguorenixa";
    out_t a, b, ta = { { 0 }, 0 }, tb = { { 0 }, 0 };
    unsigned seed = 12345, diffs = 0;
    for (int i = 0; i < 4000; i++) {
        seed = seed * 1103515245u + 12345u;
        unsigned pick = (seed >> 16) % 41;
        prime_key_event_t ev = { 0 };
        if (pick == 40) {
            ev.key = PRIME_KEY_CHAR;
            ev.code = '.';
            ev.mods = PRIME_MOD_CTRL;
        } else if (pick < 22) {
            ev.key = PRIME_KEY_CHAR;
            ev.code = ev.text = (uint8_t)letters[pick % (sizeof(letters) - 1)];
        } else if (pick < 26) {
            ev.key = PRIME_KEY_CHAR;
            ev.code = ev.text = (uint32_t)('1' + pick - 22);
        } else {
            static const uint16_t keys[] = { PRIME_KEY_SPACE, PRIME_KEY_ENTER, PRIME_KEY_BACKSPACE,
                                             PRIME_KEY_ESCAPE, PRIME_KEY_DOWN, PRIME_KEY_PAGE_DOWN,
                                             PRIME_KEY_PAGE_UP, PRIME_KEY_F11, PRIME_KEY_F12,
                                             PRIME_KEY_CHAR, PRIME_KEY_CHAR, PRIME_KEY_RIGHT,
                                             PRIME_KEY_LEFT, PRIME_KEY_HOME };
            ev.key = keys[pick - 26];
            if (ev.key == PRIME_KEY_CHAR)
                ev.code = ev.text = pick & 1 ? ',' : '.';
            if (ev.key == PRIME_KEY_SPACE)
                ev.text = ' ';
        }
        prime_keymap_apply(km, &ev);
        uint32_t ra = 0, rb = 0;
        prime_status_t sa = prime_context_process_key(ctx, &ev, &ra);
        prime_status_t sb = prime_client_process_key(cl, &ev, &rb);
        size_t na, nb;
        const char *ca = prime_context_peek_commit(ctx, &na);
        const char *cb = prime_client_peek_commit(cl, &nb);
        out_add(&ta, ca, na);
        out_add(&tb, cb, nb);
        prime_context_consume_commit(ctx, na);
        prime_client_consume_commit(cl, nb);
        observe_direct(ctx, &a);
        observe_client(cl, &b);
        if (sa != sb || ra != rb || a.len != b.len || memcmp(a.text, b.text, a.len) ||
            na != nb) {
            if (diffs++ < 3)
                fprintf(stderr, "client differs at key %d: %d/%d %x/%x\n  %.*s\n  %.*s\n", i, sa,
                        sb, ra, rb, (int)a.len, a.text, (int)b.len, b.text);
        }
    }
    CHECK(diffs == 0);
    CHECK(ta.len == tb.len && ta.len > 50 && !memcmp(ta.text, tb.text, ta.len));

    /* Direct calls agree too. */
    prime_client_set_method(cl, 1, NULL);
    prime_context_set_method(ctx, 1);
    prime_client_set_enabled(cl, true, NULL);
    prime_context_set_enabled(ctx, true, NULL);
    const char *word = "zhongguoren";
    for (const char *w = word; *w; w++) {
        prime_key_event_t ev = { PRIME_KEY_CHAR, 0, (uint32_t)*w, (uint32_t)*w };
        prime_context_process_key(ctx, &ev, NULL);
        prime_client_process_key(cl, &ev, NULL);
    }
    uint32_t ra, rb;
    CHECK(prime_context_highlight_candidate(ctx, 1, &ra) ==
              prime_client_highlight_candidate(cl, 1, &rb) &&
          ra == rb);
    CHECK(prime_context_select_candidate(ctx, 2, &ra) ==
              prime_client_select_candidate(cl, 2, &rb) &&
          ra == rb);
    CHECK(prime_context_select_candidate(ctx, 99, &ra) ==
              prime_client_select_candidate(cl, 99, &rb) &&
          ra == rb && ra == 0);
    observe_direct(ctx, &a);
    observe_client(cl, &b);
    CHECK(a.len == b.len && !memcmp(a.text, b.text, a.len));
    CHECK(prime_context_commit(ctx, &ra) == prime_client_commit(cl, &rb) && ra == rb);
    CHECK(prime_context_reset(ctx, &ra) == prime_client_reset(cl, &rb) && ra == rb);
    CHECK(prime_context_resize_segment(ctx, -1, &ra) == prime_client_resize_segment(cl, -1, &rb) &&
          ra == rb);
    prime_reading_range_t rr[4];
    uint32_t nr = 4;
    CHECK(prime_client_get_reading_ranges(cl, rr, &nr) == PRIME_OK && nr == 0);

    prime_context_destroy(ctx);
    CHECK(prime_engine_destroy(e) == PRIME_OK);
    prime_client_close(cl);

    /* Commit text the client has no room for stays in the context; it is
     * delivered once, later, and consumed in parts. */
    static const char py_on[] = "[ime]\nmethods = pp\nenabled = true\n";
    prime_client_config_t cfg2 = { host, py_on, strlen(py_on), NULL, NULL, NULL };
    CHECK(prime_client_open(&cfg2, &cl) == PRIME_OK);
    for (const char *w = "ni,"; *w; w++) {
        prime_key_event_t ev = { PRIME_KEY_CHAR, 0, (uint32_t)*w, (uint32_t)*w };
        prime_keymap_apply(km, &ev);
        prime_client_process_key(cl, &ev, NULL);
    }
    size_t n;
    g_fail_after = 0;
    const char *pending;
    CHECK(prime_client_read_commit(cl, &pending, &n) == PRIME_E_NOMEM);
    g_fail_after = -1;
    CHECK(n == 0);
    prime_state_t st;
    prime_client_get_state(cl, &st);
    CHECK(st.commit_pending == 6); /* 你， still in the context */
    const char *t = prime_client_peek_commit(cl, &n);
    CHECK(n == 6 && !memcmp(t, "你，", 6));
    prime_client_consume_commit(cl, 3);
    t = prime_client_peek_commit(cl, &n);
    CHECK(n == 3 && !memcmp(t, "，", 3));
    prime_client_consume_commit(cl, n);
    prime_client_get_state(cl, &st);
    CHECK(st.commit_pending == 0);
    prime_client_close(cl);

    /* Without methods the static engine still opens (nothing to type). */
    prime_client_config_t none = { host, "[ime]\nmethods = nope\n", 21, NULL, NULL, NULL };
    CHECK(prime_client_open(&none, &cl) == PRIME_OK && prime_client_method_count(cl) == 0);
    prime_client_close(cl);
    /* Out of memory while opening: an error and no leak. */
    for (int at = 0; at < 200; at++) {
        g_fail_after = at;
        prime_status_t s = prime_client_open(&cfg, &cl);
        bool reached = g_fail_after == -1;
        g_fail_after = -1;
        if (s == PRIME_OK)
            prime_client_close(cl);
        else
            CHECK(s == PRIME_E_NOMEM);
        if (!reached)
            break;
    }
}

void test_protocol(void)
{
    prime_keymap_t km;
    prime_keymap_load_default(&km, "sdl");
    g_dicts[0] = build(PRIME_DICT_KIND_TABLE, table_tsv, &g_dict_size[0]);
    g_dicts[1] = build(PRIME_DICT_KIND_PHONETIC, py_tsv, &g_dict_size[1]);
    CHECK(g_dicts[0] && g_dicts[1]);

    prime_host_t host = { NULL, h_alloc, h_free, h_read, h_free_file, NULL, h_write };
    prime_engine_t *e;
    CHECK(prime_engine_create(&host, &e) == PRIME_OK);
    CHECK(prime_engine_load_config(e, prime_ini, strlen(prime_ini)) == PRIME_OK);
    test_contract(e, &km);
    CHECK(prime_engine_destroy(e) == PRIME_OK);

    test_client(&km);
    CHECK(g_allocs == 0);
    free(g_dicts[0]);
    free(g_dicts[1]);
}
