/* SPDX-License-Identifier: MPL-2.0 */
/* EFI_PRIME_PROTOCOL over a prime_engine_t: see prime_service.h and the
 * contract in prime_protocol.h. */
#include <stddef.h>
#include <string.h>

#include "prime_service.h"

#define SERVICE_SIGNATURE 0x5652534d495250ull /* "PRIMSRV" */
/* Opaque handles are never recycled, even across service instances. */
static UINTN next_context_id;

/* The protocol values are the core's values; keep them in step. */
#define SAME(a, b) _Static_assert((a) == (b), #a " != " #b)
SAME(EFI_PRIME_RESULT_CONSUMED, PRIME_RESULT_CONSUMED);
SAME(EFI_PRIME_RESULT_COMMIT, PRIME_RESULT_COMMIT);
SAME(EFI_PRIME_RESULT_UPDATE, PRIME_RESULT_UPDATE);
SAME(EFI_PRIME_RESULT_STATE, PRIME_RESULT_STATE);
SAME(EFI_PRIME_METHOD_NONE, PRIME_METHOD_NONE);
SAME(EFI_PRIME_KEY_CHAR, PRIME_KEY_CHAR);
SAME(EFI_PRIME_KEY_SPACE, PRIME_KEY_SPACE);
SAME(EFI_PRIME_KEY_ENTER, PRIME_KEY_ENTER);
SAME(EFI_PRIME_KEY_TAB, PRIME_KEY_TAB);
SAME(EFI_PRIME_KEY_BACKSPACE, PRIME_KEY_BACKSPACE);
SAME(EFI_PRIME_KEY_ESCAPE, PRIME_KEY_ESCAPE);
SAME(EFI_PRIME_KEY_INSERT, PRIME_KEY_INSERT);
SAME(EFI_PRIME_KEY_DELETE, PRIME_KEY_DELETE);
SAME(EFI_PRIME_KEY_HOME, PRIME_KEY_HOME);
SAME(EFI_PRIME_KEY_END, PRIME_KEY_END);
SAME(EFI_PRIME_KEY_PAGE_UP, PRIME_KEY_PAGE_UP);
SAME(EFI_PRIME_KEY_PAGE_DOWN, PRIME_KEY_PAGE_DOWN);
SAME(EFI_PRIME_KEY_UP, PRIME_KEY_UP);
SAME(EFI_PRIME_KEY_DOWN, PRIME_KEY_DOWN);
SAME(EFI_PRIME_KEY_LEFT, PRIME_KEY_LEFT);
SAME(EFI_PRIME_KEY_RIGHT, PRIME_KEY_RIGHT);
SAME(EFI_PRIME_KEY_F1, PRIME_KEY_F1);
SAME(EFI_PRIME_KEY_F24, PRIME_KEY_F24);
SAME(EFI_PRIME_KEY_PRINT_SCREEN, PRIME_KEY_PRINT_SCREEN);
SAME(EFI_PRIME_KEY_SCROLL_LOCK, PRIME_KEY_SCROLL_LOCK);
SAME(EFI_PRIME_KEY_PAUSE, PRIME_KEY_PAUSE);
SAME(EFI_PRIME_KEY_MENU, PRIME_KEY_MENU);
SAME(EFI_PRIME_KEY_ZENKAKU_HANKAKU, PRIME_KEY_ZENKAKU_HANKAKU);
SAME(EFI_PRIME_KEY_HENKAN, PRIME_KEY_HENKAN);
SAME(EFI_PRIME_KEY_MUHENKAN, PRIME_KEY_MUHENKAN);
SAME(EFI_PRIME_KEY_KATAKANA_HIRAGANA, PRIME_KEY_KATAKANA_HIRAGANA);
SAME(EFI_PRIME_KEY_EISU, PRIME_KEY_EISU);
SAME(EFI_PRIME_KEY_HANGUL, PRIME_KEY_HANGUL);
SAME(EFI_PRIME_KEY_HANJA, PRIME_KEY_HANJA);
SAME(EFI_PRIME_KEY_MODIFIER, PRIME_KEY_MODIFIER);
SAME(EFI_PRIME_KEY_MODIFIER + 1, PRIME_KEY__COUNT);
SAME(EFI_PRIME_MOD_SHIFT, PRIME_MOD_SHIFT);
SAME(EFI_PRIME_MOD_CTRL, PRIME_MOD_CTRL);
SAME(EFI_PRIME_MOD_ALT, PRIME_MOD_ALT);
SAME(EFI_PRIME_MOD_SUPER, PRIME_MOD_SUPER);
SAME(EFI_PRIME_MOD_ALTGR, PRIME_MOD_ALTGR);
SAME(EFI_PRIME_MOD_CAPS_LOCK, PRIME_MOD_CAPS_LOCK);
SAME(EFI_PRIME_MOD_NUM_LOCK, PRIME_MOD_NUM_LOCK);
SAME(EFI_PRIME_MOD_SCROLL_LOCK, PRIME_MOD_SCROLL_LOCK);
SAME(EFI_PRIME_MOD_UNKNOWN, PRIME_MOD_UNKNOWN);
SAME(EFI_PRIME_KEYF_REPEAT, PRIME_KEYF_REPEAT);
SAME(EFI_PRIME_KEYF_PARTIAL, PRIME_KEYF_PARTIAL);
SAME(EFI_PRIME_KEYF_CTRL_CODE, PRIME_KEYF_CTRL_CODE);
SAME(EFI_PRIME_KEYF_KEYPAD, PRIME_KEYF_KEYPAD);
SAME(EFI_PRIME_KEYF_REMAPPED, PRIME_KEYF_REMAPPED);
SAME(EFI_PRIME_ACTION_IME_TOGGLE, PRIME_ACTION_IME_TOGGLE);
SAME(EFI_PRIME_ACTION_METHOD_NEXT, PRIME_ACTION_METHOD_NEXT);
SAME(EFI_PRIME_ACTION_TO_HIRAGANA, PRIME_ACTION_TO_HIRAGANA);
SAME(EFI_PRIME_ACTION_TO_KATAKANA, PRIME_ACTION_TO_KATAKANA);
SAME(EFI_PRIME_ACTION_TO_HALF_KATAKANA, PRIME_ACTION_TO_HALF_KATAKANA);
SAME(EFI_PRIME_ACTION_TO_FULL_ALNUM, PRIME_ACTION_TO_FULL_ALNUM);
SAME(EFI_PRIME_ACTION_TO_HALF_ALNUM, PRIME_ACTION_TO_HALF_ALNUM);
SAME(EFI_PRIME_ACTION_CONVERT, PRIME_ACTION_CONVERT);
SAME(EFI_PRIME_ACTION_CANDIDATE_PREV, PRIME_ACTION_CANDIDATE_PREV);
SAME(EFI_PRIME_ACTION_CANDIDATE_NEXT, PRIME_ACTION_CANDIDATE_NEXT);
SAME(EFI_PRIME_ACTION_COMMIT, PRIME_ACTION_COMMIT);
SAME(EFI_PRIME_ACTION_CANCEL, PRIME_ACTION_CANCEL);
SAME(EFI_PRIME_ACTION_SEGMENT_PREV, PRIME_ACTION_SEGMENT_PREV);
SAME(EFI_PRIME_ACTION_SEGMENT_NEXT, PRIME_ACTION_SEGMENT_NEXT);
SAME(EFI_PRIME_ACTION_SEGMENT_SHRINK, PRIME_ACTION_SEGMENT_SHRINK);
SAME(EFI_PRIME_ACTION_SEGMENT_EXPAND, PRIME_ACTION_SEGMENT_EXPAND);
SAME(EFI_PRIME_ACTION_PAGE_PREV, PRIME_ACTION_PAGE_PREV);
SAME(EFI_PRIME_ACTION_PAGE_NEXT, PRIME_ACTION_PAGE_NEXT);
SAME(EFI_PRIME_ACTION_SELECT_1, PRIME_ACTION_SELECT_1);
SAME(EFI_PRIME_ACTION_SELECT_9, PRIME_ACTION_SELECT_9);
SAME(EFI_PRIME_ACTION_BACKSPACE, PRIME_ACTION_BACKSPACE);
SAME(EFI_PRIME_ACTION_DELETE, PRIME_ACTION_DELETE);
SAME(EFI_PRIME_ACTION_PUNCT_TOGGLE, PRIME_ACTION_PUNCT_TOGGLE);
SAME(EFI_PRIME_ACTION_PUNCT_TOGGLE + 1, PRIME_ACTION__COUNT);
SAME(EFI_PRIME_SEGMENT_INPUT, PRIME_SEGMENT_INPUT);
SAME(EFI_PRIME_SEGMENT_CONVERTED, PRIME_SEGMENT_CONVERTED);
SAME(EFI_PRIME_SEGMENT_FOCUSED, PRIME_SEGMENT_FOCUSED);
/* Revision 1.0 layouts: later revisions may only append. */
SAME(sizeof(EFI_PRIME_KEY_EVENT), 20);
SAME(sizeof(EFI_PRIME_STATE), 48);
SAME(sizeof(EFI_PRIME_LIST), 16);
SAME(sizeof(EFI_PRIME_METHOD_INFO), 40);
SAME(sizeof(EFI_PRIME_SEGMENT), 20);
SAME(sizeof(EFI_PRIME_CANDIDATE), 16);

typedef struct svc_context svc_context_t;
struct svc_context {
    EFI_PRIME_CONTEXT handle;
    svc_context_t *next;
    prime_context_t *ctx;
};

struct prime_service {
    EFI_PRIME_PROTOCOL proto; /* first: This -> service */
    UINT64 signature;
    prime_engine_t *engine;
    prime_service_host_t host;
    svc_context_t *contexts;
    uint32_t context_count;
    bool shut_down;
};

EFI_STATUS prime_service_efi_status(prime_status_t st)
{
    switch (st) {
    case PRIME_OK:
        return EFI_SUCCESS;
    case PRIME_E_INVALID:
        return EFI_INVALID_PARAMETER;
    case PRIME_E_NOMEM:
        return EFI_OUT_OF_RESOURCES;
    case PRIME_E_NOT_FOUND:
        return EFI_NOT_FOUND;
    case PRIME_E_FORMAT:
        return EFI_VOLUME_CORRUPTED;
    case PRIME_E_BUFFER_TOO_SMALL:
        return EFI_BUFFER_TOO_SMALL;
    case PRIME_E_IO:
        return EFI_DEVICE_ERROR;
    case PRIME_E_UNSUPPORTED:
        return EFI_UNSUPPORTED;
    case PRIME_E_BUSY:
        return EFI_ACCESS_DENIED;
    }
    return EFI_DEVICE_ERROR;
}

/* ------------------------------------------------------------- lookup */

static EFI_STATUS get_service(EFI_PRIME_PROTOCOL *This, prime_service_t **out)
{
    prime_service_t *s = (prime_service_t *)This;
    if (!s || s->signature != SERVICE_SIGNATURE)
        return EFI_INVALID_PARAMETER;
    if (s->shut_down)
        return EFI_UNSUPPORTED;
    *out = s;
    return EFI_SUCCESS;
}

/* Handles are tokens, independent of the allocation backing the context. */
static EFI_STATUS get_context(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                              prime_service_t **service, prime_context_t **ctx)
{
    prime_service_t *s;
    EFI_STATUS st = get_service(This, &s);
    if (EFI_ERROR(st))
        return st;
    for (svc_context_t *c = s->contexts; c; c = c->next) {
        if (c->handle == Context) {
            *service = s;
            *ctx = c->ctx;
            return EFI_SUCCESS;
        }
    }
    return EFI_INVALID_PARAMETER;
}

/* After a call that may have learned something: throttled save. */
static void after_change(prime_service_t *s)
{
    if (s->host.ticks_ms)
        prime_engine_save_user(s->engine, s->host.ticks_ms(s->host.user), false);
}

static EFI_STATUS changed(prime_service_t *s, prime_status_t st, uint32_t r, UINT32 *Result)
{
    if (Result)
        *Result = st == PRIME_OK ? r : 0;
    if (st == PRIME_OK)
        after_change(s);
    return prime_service_efi_status(st);
}

/* ----------------------------------------------------------- lists */

/* A list buffer being sized (base == NULL) or filled. */
typedef struct {
    UINT8 *base;
    size_t entries;  /* offset of the first entry */
    size_t pool;     /* next string offset */
} list_t;

static void list_begin(list_t *l, void *base, UINT32 count, UINT32 entry_size, UINT32 total)
{
    l->base = base;
    l->entries = sizeof(EFI_PRIME_LIST);
    l->pool = l->entries + (size_t)count * entry_size;
    if (base) {
        EFI_PRIME_LIST h = { sizeof(EFI_PRIME_LIST), count, entry_size, total };
        memcpy(base, &h, sizeof(h));
    }
}

static EFI_PRIME_STRING list_string(list_t *l, const char *s, size_t n)
{
    EFI_PRIME_STRING r = { (UINT32)l->pool, (UINT32)n };
    if (l->base && n)
        memcpy(l->base + l->pool, s, n);
    l->pool += n;
    return r;
}

static void list_entry(list_t *l, UINT32 index, UINT32 entry_size, const void *e)
{
    if (l->base)
        memcpy(l->base + l->entries + (size_t)index * entry_size, e, entry_size);
}

/* Two passes: measure, then fill if the buffer is large enough. */
static EFI_STATUS list_check(UINTN *BufferSize, VOID *Buffer, size_t need)
{
    if (!BufferSize)
        return EFI_INVALID_PARAMETER;
    if (need > (UINT32)-1)
        return EFI_OUT_OF_RESOURCES;
    if (*BufferSize < need || !Buffer) {
        *BufferSize = need;
        return EFI_BUFFER_TOO_SMALL;
    }
    if ((UINTN)Buffer & 3)
        return EFI_INVALID_PARAMETER;
    *BufferSize = need;
    return EFI_SUCCESS;
}

/* -------------------------------------------------------- functions */

static size_t slen(const char *s)
{
    return s ? strlen(s) : 0;
}

static void fill_methods(prime_engine_t *e, list_t *l)
{
    uint32_t n = prime_engine_method_count(e);
    list_begin(l, l->base, n, sizeof(EFI_PRIME_METHOD_INFO), n);
    for (uint32_t i = 0; i < n; i++) {
        prime_method_info_t m = { 0 };
        EFI_PRIME_METHOD_INFO x;
        prime_engine_method_info(e, i, &m);
        x.Id = list_string(l, m.id, slen(m.id));
        x.Name = list_string(l, m.name, slen(m.name));
        x.Language = list_string(l, m.language, slen(m.language));
        x.Engine = list_string(l, m.engine, slen(m.engine));
        x.Indicator = list_string(l, m.indicator, slen(m.indicator));
        list_entry(l, i, sizeof(x), &x);
    }
}

static EFI_STATUS EFIAPI enum_methods(EFI_PRIME_PROTOCOL *This, UINTN *BufferSize, VOID *Buffer)
{
    prime_service_t *s;
    EFI_STATUS st = get_service(This, &s);
    if (EFI_ERROR(st))
        return st;
    list_t l = { NULL, 0, 0 };
    fill_methods(s->engine, &l);
    st = list_check(BufferSize, Buffer, l.pool);
    if (EFI_ERROR(st))
        return st;
    l.base = Buffer;
    fill_methods(s->engine, &l);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI create_context(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT *Context)
{
    prime_service_t *s;
    EFI_STATUS st = get_service(This, &s);
    if (EFI_ERROR(st))
        return st;
    if (!Context)
        return EFI_INVALID_PARAMETER;
    if (next_context_id == (UINTN)-1)
        return EFI_OUT_OF_RESOURCES;
    svc_context_t *c = s->host.alloc(s->host.user, sizeof(*c));
    if (!c)
        return EFI_OUT_OF_RESOURCES;
    prime_status_t ps = prime_context_create(s->engine, &c->ctx);
    if (ps != PRIME_OK) {
        s->host.free(s->host.user, c);
        return prime_service_efi_status(ps);
    }
    c->handle = (EFI_PRIME_CONTEXT)++next_context_id;
    c->next = s->contexts;
    s->contexts = c;
    s->context_count++;
    *Context = c->handle;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI destroy_context(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (EFI_ERROR(st))
        return st;
    for (svc_context_t **p = &s->contexts; *p; p = &(*p)->next) {
        if ((*p)->handle == Context) {
            svc_context_t *c = *p;
            *p = c->next;
            prime_context_destroy(c->ctx);
            s->host.free(s->host.user, c);
            s->context_count--;
            break;
        }
    }
    /* The last application closed: save what was learned now. */
    if (!s->context_count)
        prime_engine_save_user(s->engine, s->host.ticks_ms ? s->host.ticks_ms(s->host.user) : 0,
                               true);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI set_method(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                    UINT32 Method, UINT32 *Result)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (Result)
        *Result = 0;
    if (EFI_ERROR(st))
        return st;
    prime_state_t before;
    prime_context_get_state(ctx, &before);
    prime_status_t ps = prime_context_set_method(ctx, Method);
    return changed(s, ps, PRIME_RESULT_STATE | (before.composing ? PRIME_RESULT_UPDATE : 0),
                   Result);
}

static EFI_STATUS EFIAPI set_enabled(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                     BOOLEAN Enabled, UINT32 *Result)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (Result)
        *Result = 0;
    if (EFI_ERROR(st))
        return st;
    uint32_t r = 0;
    prime_status_t ps = prime_context_set_enabled(ctx, Enabled != FALSE, &r);
    return changed(s, ps, r, Result);
}

static EFI_STATUS EFIAPI process_key(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                     CONST EFI_PRIME_KEY_EVENT *Key, UINT32 *Result)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (Result)
        *Result = 0;
    if (EFI_ERROR(st))
        return st;
    if (!Key || Key->Size < sizeof(EFI_PRIME_KEY_EVENT) || Key->Key >= PRIME_KEY__COUNT ||
        Key->Action >= PRIME_ACTION__COUNT)
        return EFI_INVALID_PARAMETER;
    prime_key_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.key = Key->Key;
    ev.mods = Key->Modifiers;
    ev.code = Key->Code;
    ev.text = Key->Text;
    ev.action = Key->Action;
    ev.flags = Key->Flags;
    uint32_t r = 0;
    prime_status_t ps = prime_context_process_key(ctx, &ev, &r);
    return changed(s, ps, r, Result);
}

static EFI_STATUS EFIAPI get_state(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                   EFI_PRIME_STATE *State)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (EFI_ERROR(st))
        return st;
    if (!State || State->Size < sizeof(EFI_PRIME_STATE))
        return EFI_INVALID_PARAMETER;
    prime_state_t ps;
    size_t plen;
    prime_context_get_state(ctx, &ps);
    prime_context_preedit(ctx, &plen);
    EFI_PRIME_STATE x;
    x.Size = sizeof(x);
    x.Flags = (ps.enabled ? EFI_PRIME_STATE_ENABLED : 0) |
              (ps.composing ? EFI_PRIME_STATE_COMPOSING : 0) |
              (ps.has_punct ? EFI_PRIME_STATE_HAS_PUNCT : 0) |
              (ps.ascii_punct ? EFI_PRIME_STATE_ASCII_PUNCT : 0);
    x.Method = ps.method;
    x.CandidateCount = ps.candidate_count;
    x.PageSize = ps.page_size;
    x.PageStart = ps.page_start;
    x.Highlight = ps.highlight;
    x.SegmentCount = ps.segment_count;
    x.FocusSegment = ps.focus_segment;
    x.Cursor = ps.cursor;
    x.PreeditLength = (UINT32)plen;
    x.CommitPending = (UINT32)ps.commit_pending;
    memcpy(State, &x, sizeof(x));
    return EFI_SUCCESS;
}

/* Copy bytes, all or nothing. */
static EFI_STATUS copy_out(UINTN *BufferSize, CHAR8 *Buffer, const char *s, size_t n)
{
    if (!BufferSize)
        return EFI_INVALID_PARAMETER;
    if (*BufferSize < n || (n && !Buffer)) {
        *BufferSize = n;
        return EFI_BUFFER_TOO_SMALL;
    }
    if (n)
        memcpy(Buffer, s, n);
    *BufferSize = n;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI get_preedit(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                     UINTN *BufferSize, CHAR8 *Buffer)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (EFI_ERROR(st))
        return st;
    size_t n;
    const char *p = prime_context_preedit(ctx, &n);
    return copy_out(BufferSize, Buffer, p, n);
}

static EFI_STATUS EFIAPI get_segments(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                      UINTN *BufferSize, VOID *Buffer)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (EFI_ERROR(st))
        return st;
    prime_segment_t seg[PRIME_MAX_SEGMENTS];
    prime_reading_range_t rr[PRIME_MAX_SEGMENTS];
    uint32_t n = PRIME_MAX_SEGMENTS, nr = PRIME_MAX_SEGMENTS;
    if (prime_context_get_segments(ctx, seg, &n) != PRIME_OK)
        return EFI_DEVICE_ERROR; /* cannot exceed PRIME_MAX_SEGMENTS */
    if (prime_context_get_reading_ranges(ctx, rr, &nr) != PRIME_OK || nr != n)
        nr = 0;
    list_t l;
    list_begin(&l, NULL, n, sizeof(EFI_PRIME_SEGMENT), n);
    st = list_check(BufferSize, Buffer, l.pool);
    if (EFI_ERROR(st))
        return st;
    list_begin(&l, Buffer, n, sizeof(EFI_PRIME_SEGMENT), n);
    for (uint32_t i = 0; i < n; i++) {
        EFI_PRIME_SEGMENT x = { seg[i].start, seg[i].length, seg[i].status,
                                nr ? rr[i].begin : 0, nr ? rr[i].end : 0 };
        list_entry(&l, i, sizeof(x), &x);
    }
    return EFI_SUCCESS;
}

static void fill_candidates(prime_context_t *ctx, list_t *l, uint32_t first, uint32_t n,
                            uint32_t total)
{
    prime_candidate_t cand[32];
    list_begin(l, l->base, n, sizeof(EFI_PRIME_CANDIDATE), total);
    for (uint32_t done = 0; done < n;) {
        uint32_t want = n - done < 32 ? n - done : 32;
        uint32_t got = prime_context_get_candidates(ctx, first + done, cand, want);
        for (uint32_t i = 0; i < got; i++) {
            EFI_PRIME_CANDIDATE x;
            x.Text = list_string(l, cand[i].text, cand[i].text_len);
            x.Comment = list_string(l, cand[i].comment, cand[i].comment_len);
            list_entry(l, done + i, sizeof(x), &x);
        }
        if (got < want)
            break;
        done += got;
    }
}

static EFI_STATUS EFIAPI get_candidates(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                        UINT32 First, UINT32 Count, UINTN *BufferSize,
                                        VOID *Buffer)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (EFI_ERROR(st))
        return st;
    prime_state_t ps;
    prime_context_get_state(ctx, &ps);
    uint32_t total = ps.candidate_count;
    uint32_t n = First < total ? total - First : 0;
    if (n > Count)
        n = Count;
    list_t l = { NULL, 0, 0 };
    fill_candidates(ctx, &l, First, n, total);
    st = list_check(BufferSize, Buffer, l.pool);
    if (EFI_ERROR(st))
        return st;
    l.base = Buffer;
    fill_candidates(ctx, &l, First, n, total);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI select_candidate(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                          UINT32 Index, UINT32 *Result)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (Result)
        *Result = 0;
    if (EFI_ERROR(st))
        return st;
    uint32_t r = 0;
    prime_status_t ps = prime_context_select_candidate(ctx, Index, &r);
    return changed(s, ps, r, Result);
}

static EFI_STATUS EFIAPI highlight_candidate(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                             UINT32 Index, UINT32 *Result)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (Result)
        *Result = 0;
    if (EFI_ERROR(st))
        return st;
    uint32_t r = 0;
    prime_status_t ps = prime_context_highlight_candidate(ctx, Index, &r);
    return changed(s, ps, r, Result);
}

static EFI_STATUS EFIAPI resize_segment(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                        INT32 Delta, UINT32 *Result)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (Result)
        *Result = 0;
    if (EFI_ERROR(st))
        return st;
    uint32_t r = 0;
    prime_status_t ps = prime_context_resize_segment(ctx, Delta, &r);
    return changed(s, ps, r, Result);
}

static EFI_STATUS EFIAPI commit(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                UINT32 *Result)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (Result)
        *Result = 0;
    if (EFI_ERROR(st))
        return st;
    uint32_t r = 0;
    prime_status_t ps = prime_context_commit(ctx, &r);
    return changed(s, ps, r, Result);
}

static EFI_STATUS EFIAPI reset(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                               UINT32 *Result)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (Result)
        *Result = 0;
    if (EFI_ERROR(st))
        return st;
    uint32_t r = 0;
    prime_status_t ps = prime_context_reset(ctx, &r);
    return changed(s, ps, r, Result);
}

static EFI_STATUS EFIAPI take_commit(EFI_PRIME_PROTOCOL *This, EFI_PRIME_CONTEXT Context,
                                     UINTN *BufferSize, CHAR8 *Buffer)
{
    prime_service_t *s;
    prime_context_t *ctx;
    EFI_STATUS st = get_context(This, Context, &s, &ctx);
    if (EFI_ERROR(st))
        return st;
    size_t n;
    const char *text = prime_context_peek_commit(ctx, &n);
    st = copy_out(BufferSize, Buffer, text, n);
    if (!EFI_ERROR(st))
        prime_context_consume_commit(ctx, n);
    return st;
}

/* ----------------------------------------------------------- service */

prime_status_t prime_service_create(prime_engine_t *engine, const prime_service_host_t *host,
                                    prime_service_t **out)
{
    *out = NULL;
    if (!engine || !host || !host->alloc || !host->free)
        return PRIME_E_INVALID;
    prime_service_t *s = host->alloc(host->user, sizeof(*s));
    if (!s)
        return PRIME_E_NOMEM;
    memset(s, 0, sizeof(*s));
    s->signature = SERVICE_SIGNATURE;
    s->engine = engine;
    s->host = *host;
    EFI_PRIME_PROTOCOL *p = &s->proto;
    p->Revision = EFI_PRIME_PROTOCOL_REVISION;
    p->Size = sizeof(*p);
    p->EnumMethods = enum_methods;
    p->CreateContext = create_context;
    p->DestroyContext = destroy_context;
    p->SetMethod = set_method;
    p->SetEnabled = set_enabled;
    p->ProcessKey = process_key;
    p->GetState = get_state;
    p->GetPreedit = get_preedit;
    p->GetSegments = get_segments;
    p->GetCandidates = get_candidates;
    p->SelectCandidate = select_candidate;
    p->HighlightCandidate = highlight_candidate;
    p->ResizeSegment = resize_segment;
    p->Commit = commit;
    p->Reset = reset;
    p->TakeCommit = take_commit;
    *out = s;
    return PRIME_OK;
}

EFI_PRIME_PROTOCOL *prime_service_protocol(prime_service_t *s)
{
    return &s->proto;
}

uint32_t prime_service_context_count(const prime_service_t *s)
{
    return s->context_count;
}

void prime_service_shutdown(prime_service_t *s)
{
    s->shut_down = true;
}

prime_status_t prime_service_destroy(prime_service_t *s)
{
    if (!s)
        return PRIME_OK;
    if (s->context_count && !s->shut_down)
        return PRIME_E_BUSY;
    /* After shutdown (a host test; firmware never gets here) the contexts
     * go too, unsaved. */
    while (s->contexts) {
        svc_context_t *c = s->contexts;
        s->contexts = c->next;
        prime_context_destroy(c->ctx);
        s->host.free(s->host.user, c);
    }
    s->context_count = 0;
    if (!s->shut_down)
        prime_engine_save_user(s->engine, s->host.ticks_ms ? s->host.ticks_ms(s->host.user) : 0,
                               true);
    s->signature = 0;
    s->host.free(s->host.user, s);
    return PRIME_OK;
}
