/* SPDX-License-Identifier: MPL-2.0 */
/* PRIME client: see prime_client.h. */
#include <stdio.h>
#include <string.h>

#include "prime_client.h"
#include "prime_ini.h"
#include "prime_service.h"
#ifdef PRIME_CLIENT_UEFI
#include "uefi_base.h"
#endif

typedef struct cbuf {
    void *p;
    size_t cap;
} cbuf_t;

struct prime_client {
    prime_client_config_t cfg;
    prime_client_mode_t mode;
    EFI_PRIME_PROTOCOL *p;
    EFI_PRIME_CONTEXT ctx;

    /* Static mode. */
    prime_engine_t *engine;
    prime_service_t *service;

    uint32_t nmethods;
    prime_method_info_t *methods;
    char *method_strings;

    cbuf_t preedit, segments, candidates, commit;
    size_t commit_len;  /* text taken from the context, not yet consumed */
    size_t list_len;    /* valid bytes of the last list fetched */
};

/* ------------------------------------------------------------ helpers */

static prime_status_t from_efi(EFI_STATUS s)
{
    if (s == EFI_SUCCESS)
        return PRIME_OK;
    if (s == EFI_OUT_OF_RESOURCES)
        return PRIME_E_NOMEM;
    if (s == EFI_NOT_FOUND)
        return PRIME_E_NOT_FOUND;
    if (s == EFI_BUFFER_TOO_SMALL)
        return PRIME_E_BUFFER_TOO_SMALL;
    if (s == EFI_INVALID_PARAMETER)
        return PRIME_E_INVALID;
    if (s == EFI_UNSUPPORTED)
        return PRIME_E_UNSUPPORTED;
    if (s == EFI_ACCESS_DENIED)
        return PRIME_E_BUSY;
    if (s == EFI_VOLUME_CORRUPTED)
        return PRIME_E_FORMAT;
    return PRIME_E_IO;
}

static void client_log(prime_client_t *c, const char *msg)
{
    if (c->cfg.host.log)
        c->cfg.host.log(c->cfg.host.user, msg);
}

static void *c_alloc(prime_client_t *c, size_t n)
{
    return c->cfg.host.alloc(c->cfg.host.user, n ? n : 1);
}

static void c_free(prime_client_t *c, void *p)
{
    if (p)
        c->cfg.host.free(c->cfg.host.user, p);
}

/* Grow b to at least need bytes (contents are kept up to keep bytes). */
static bool grow(prime_client_t *c, cbuf_t *b, size_t need, size_t keep)
{
    if (need <= b->cap)
        return true;
    size_t cap = b->cap ? b->cap * 2 : 256;
    while (cap < need)
        cap *= 2;
    void *p = c_alloc(c, cap);
    if (!p)
        return false;
    if (keep)
        memcpy(p, b->p, keep);
    c_free(c, b->p);
    b->p = p;
    b->cap = cap;
    return true;
}

/* ------------------------------------------------------------- config */

typedef enum { DRIVER_AUTO, DRIVER_RESIDENT, DRIVER_OFF } driver_policy_t;

static bool ini_cb(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                   unsigned line)
{
    driver_policy_t *d = user;
    (void)line;
    if (!prime_span_eq(section, "ime") || !prime_span_eq(key, "driver"))
        return true;
    if (prime_span_eq(value, "auto"))
        *d = DRIVER_AUTO;
    else if (prime_span_eq(value, "resident"))
        *d = DRIVER_RESIDENT;
    else if (prime_span_eq(value, "off"))
        *d = DRIVER_OFF;
    return true;
}

/* ---------------------------------------------------------- UEFI part */

#ifdef PRIME_CLIENT_UEFI
static EFI_GUID guid_prime = EFI_PRIME_PROTOCOL_GUID;
static EFI_GUID guid_loaded_image = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID guid_device_path = EFI_DEVICE_PATH_PROTOCOL_GUID;

static EFI_PRIME_PROTOCOL *locate(EFI_BOOT_SERVICES *bs)
{
    EFI_PRIME_PROTOCOL *p = NULL;
    if (bs->LocateProtocol(&guid_prime, NULL, (VOID **)&p) != EFI_SUCCESS || !p)
        return NULL;
    if (EFI_PRIME_REVISION_MAJOR(p->Revision) !=
            EFI_PRIME_REVISION_MAJOR(EFI_PRIME_PROTOCOL_REVISION) ||
        p->Size < sizeof(EFI_PRIME_PROTOCOL))
        return NULL;
    return p;
}

static size_t dp_size(const EFI_DEVICE_PATH_PROTOCOL *dp)
{
    size_t n = 0;
    while (dp->Type != END_DEVICE_PATH_TYPE) {
        size_t len = (size_t)dp->Length[0] | (size_t)dp->Length[1] << 8;
        if (len < sizeof(*dp) || n > 4096)
            return 0;
        n += len;
        dp = (const EFI_DEVICE_PATH_PROTOCOL *)((const UINT8 *)dp + len);
    }
    return n;
}

/* Load and start PrimeDxe.efi from the directory of image. */
static bool load_driver(prime_client_t *c, EFI_HANDLE image, EFI_BOOT_SERVICES *bs)
{
    static const CHAR16 name[] = L"PrimeDxe.efi";
    CHAR16 path[300];
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    EFI_DEVICE_PATH_PROTOCOL *dev = NULL;

    if (!prime_uefi_image_path(image, path, sizeof(path) / sizeof(path[0])) ||
        bs->HandleProtocol(image, &guid_loaded_image, (VOID **)&li) != EFI_SUCCESS || !li ||
        bs->HandleProtocol(li->DeviceHandle, &guid_device_path, (VOID **)&dev) != EFI_SUCCESS ||
        !dev)
        return false;
    size_t n = 0;
    while (path[n])
        n++;
    while (n > 0 && path[n - 1] != L'\\')
        n--;
    size_t nlen = sizeof(name) / sizeof(name[0]); /* with the NUL */
    if (n + nlen > sizeof(path) / sizeof(path[0]))
        return false;
    memcpy(path + n, name, nlen * sizeof(CHAR16));
    n += nlen;

    /* <device path of the volume> / FilePath(path) / End */
    size_t head = dp_size(dev), node = sizeof(EFI_DEVICE_PATH_PROTOCOL) + n * sizeof(CHAR16);
    if (!head || node > 0xffff)
        return false;
    UINT8 *full = c_alloc(c, head + node + sizeof(EFI_DEVICE_PATH_PROTOCOL));
    if (!full)
        return false;
    memcpy(full, dev, head);
    EFI_DEVICE_PATH_PROTOCOL *f = (EFI_DEVICE_PATH_PROTOCOL *)(full + head);
    f->Type = MEDIA_DEVICE_PATH;
    f->SubType = MEDIA_FILEPATH_DP;
    f->Length[0] = (UINT8)node;
    f->Length[1] = (UINT8)(node >> 8);
    memcpy(full + head + sizeof(*f), path, n * sizeof(CHAR16));
    EFI_DEVICE_PATH_PROTOCOL *end = (EFI_DEVICE_PATH_PROTOCOL *)(full + head + node);
    end->Type = END_DEVICE_PATH_TYPE;
    end->SubType = END_ENTIRE_DEVICE_PATH_SUBTYPE;
    end->Length[0] = sizeof(*end);
    end->Length[1] = 0;

    EFI_HANDLE h = NULL;
    EFI_STATUS s = bs->LoadImage(FALSE, image, (EFI_DEVICE_PATH_PROTOCOL *)full, NULL, 0, &h);
    c_free(c, full);
    if (EFI_ERROR(s)) {
        /* A Secure Boot refusal still returns a handle to unload. */
        if (h)
            bs->UnloadImage(h);
        client_log(c, s == EFI_NOT_FOUND ? "PrimeDxe.efi not found"
                      : s == EFI_SECURITY_VIOLATION
                          ? "PrimeDxe.efi refused by Secure Boot"
                          : "cannot load PrimeDxe.efi");
        return false;
    }
    /* The application owns the screen: the driver must not print. */
    static CHAR16 quiet[] = L"quiet";
    EFI_LOADED_IMAGE_PROTOCOL *child = NULL;
    if (bs->HandleProtocol(h, &guid_loaded_image, (VOID **)&child) == EFI_SUCCESS && child) {
        child->LoadOptions = quiet;
        child->LoadOptionsSize = sizeof(quiet);
    }
    /* A driver whose entry point fails is unloaded by the firmware. */
    s = bs->StartImage(h, NULL, NULL);
    if (EFI_ERROR(s) && s != EFI_ALREADY_STARTED) {
        client_log(c, "PrimeDxe.efi did not start");
        return false;
    }
    return true;
}

static void connect_driver(prime_client_t *c, driver_policy_t policy)
{
    EFI_HANDLE image = c->cfg.efi_image;
    EFI_SYSTEM_TABLE *st = c->cfg.efi_system_table;
    if (policy == DRIVER_OFF || !image || !st)
        return;
    EFI_BOOT_SERVICES *bs = st->BootServices;
    if ((c->p = locate(bs)) != NULL) {
        c->mode = PRIME_CLIENT_RESIDENT;
    } else if (policy == DRIVER_AUTO && load_driver(c, image, bs) && (c->p = locate(bs))) {
        c->mode = PRIME_CLIENT_LOADED;
    }
}
#endif

/* --------------------------------------------------------- static part */

static uint32_t service_ticks(void *user)
{
    prime_client_t *c = user;
    return c->cfg.ticks_ms ? c->cfg.ticks_ms() : 0;
}

static void *service_alloc(void *user, size_t n)
{
    prime_client_t *c = user;
    return c->cfg.host.alloc(c->cfg.host.user, n);
}

static void service_free(void *user, void *p)
{
    prime_client_t *c = user;
    c->cfg.host.free(c->cfg.host.user, p);
}

static prime_status_t open_static(prime_client_t *c)
{
    prime_status_t st = prime_engine_create(&c->cfg.host, &c->engine);
    if (st != PRIME_OK)
        return st;
    if (c->cfg.ini)
        prime_engine_load_config(c->engine, c->cfg.ini, c->cfg.ini_len);
    prime_service_host_t sh = { c, service_alloc, service_free,
                                c->cfg.ticks_ms ? service_ticks : NULL };
    st = prime_service_create(c->engine, &sh, &c->service);
    if (st != PRIME_OK)
        return st;
    c->p = prime_service_protocol(c->service);
    c->mode = PRIME_CLIENT_STATIC;
    return PRIME_OK;
}

/* ----------------------------------------------------------- methods */

static const EFI_PRIME_LIST *list_header(const void *buf, size_t len, size_t entry)
{
    const EFI_PRIME_LIST *h = buf;
    if (len < sizeof(*h) || h->Size < sizeof(*h) || h->EntrySize < entry || h->Size > len ||
        (len - h->Size) / h->EntrySize < h->Count)
        return NULL;
    return h;
}

static const void *list_entry(const EFI_PRIME_LIST *h, uint32_t i)
{
    return (const UINT8 *)h + h->Size + (size_t)i * h->EntrySize;
}

static bool string_ok(EFI_PRIME_STRING s, size_t len)
{
    return s.Offset <= len && s.Length <= len - s.Offset;
}

/* Fetch a list query into b, growing it until the result fits. */
#define FETCH(c, b, call)                                                     \
    do {                                                                      \
        for (int tries_ = 0;; tries_++) {                                     \
            UINTN size_ = (b)->cap;                                           \
            EFI_STATUS s_ = (call);                                           \
            if (s_ == EFI_BUFFER_TOO_SMALL && tries_ < 4) {                   \
                if (grow((c), (b), size_, 0))                                 \
                    continue;                                                 \
                s_ = EFI_OUT_OF_RESOURCES;                                    \
            }                                                                 \
            status = s_;                                                      \
            (c)->list_len = EFI_ERROR(s_) ? 0 : size_;                        \
            break;                                                            \
        }                                                                     \
    } while (0)

static prime_status_t load_methods(prime_client_t *c)
{
    cbuf_t b = { NULL, 0 };
    EFI_STATUS status;
    FETCH(c, &b, c->p->EnumMethods(c->p, &size_, b.p));
    if (EFI_ERROR(status)) {
        c_free(c, b.p);
        return from_efi(status);
    }
    const EFI_PRIME_LIST *h = list_header(b.p, c->list_len, sizeof(EFI_PRIME_METHOD_INFO));
    size_t len = c->list_len, strings = 0;
    for (uint32_t i = 0; h && i < h->Count; i++) {
        const EFI_PRIME_METHOD_INFO *m = list_entry(h, i);
        const EFI_PRIME_STRING *f[5] = { &m->Id, &m->Name, &m->Language, &m->Engine, &m->Indicator };
        for (int k = 0; k < 5; k++) {
            if (!string_ok(*f[k], len))
                h = NULL;
            else
                strings += f[k]->Length + 1;
        }
    }
    prime_status_t st = h ? PRIME_OK : PRIME_E_FORMAT;
    if (h && h->Count) {
        c->methods = c_alloc(c, h->Count * sizeof(*c->methods));
        c->method_strings = c_alloc(c, strings);
        if (!c->methods || !c->method_strings)
            st = PRIME_E_NOMEM;
    }
    if (st == PRIME_OK && h) {
        char *out = c->method_strings;
        for (uint32_t i = 0; i < h->Count; i++) {
            const EFI_PRIME_METHOD_INFO *m = list_entry(h, i);
            const EFI_PRIME_STRING *f[5] = { &m->Id, &m->Name, &m->Language, &m->Engine,
                                             &m->Indicator };
            const char **dst[5] = { &c->methods[i].id, &c->methods[i].name,
                                    &c->methods[i].language, &c->methods[i].engine,
                                    &c->methods[i].indicator };
            for (int k = 0; k < 5; k++) {
                memcpy(out, (const char *)b.p + f[k]->Offset, f[k]->Length);
                out[f[k]->Length] = '\0';
                *dst[k] = out;
                out += f[k]->Length + 1;
            }
        }
        c->nmethods = h->Count;
    }
    c_free(c, b.p);
    return st;
}

/* ------------------------------------------------------------- client */

static void release(prime_client_t *c)
{
    if (c->ctx)
        c->p->DestroyContext(c->p, c->ctx);
    if (c->service && prime_service_destroy(c->service) != PRIME_OK)
        client_log(c, "contexts left open");
    prime_engine_destroy(c->engine);
    c_free(c, c->methods);
    c_free(c, c->method_strings);
    c_free(c, c->preedit.p);
    c_free(c, c->segments.p);
    c_free(c, c->candidates.p);
    c_free(c, c->commit.p);
    c->cfg.host.free(c->cfg.host.user, c);
}

prime_status_t prime_client_open(const prime_client_config_t *cfg, prime_client_t **out)
{
    *out = NULL;
    if (!cfg || !cfg->host.alloc || !cfg->host.free)
        return PRIME_E_INVALID;
    prime_client_t *c = cfg->host.alloc(cfg->host.user, sizeof(*c));
    if (!c)
        return PRIME_E_NOMEM;
    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;

    driver_policy_t policy = DRIVER_AUTO;
    if (cfg->ini)
        prime_ini_parse(cfg->ini, cfg->ini_len, ini_cb, &policy, NULL);
#ifdef PRIME_CLIENT_UEFI
    connect_driver(c, policy);
#else
    (void)policy;
#endif
    prime_status_t st = PRIME_OK;
    if (!c->p)
        st = open_static(c);
    if (st == PRIME_OK)
        st = load_methods(c);
    if (st == PRIME_OK)
        st = from_efi(c->p->CreateContext(c->p, &c->ctx));
    if (st != PRIME_OK) {
        c->ctx = NULL;
        release(c);
        return st;
    }
    c->cfg.ini = NULL; /* the caller's buffer, only read while opening */
    c->cfg.ini_len = 0;
    char msg[96];
    snprintf(msg, sizeof(msg), "client: %s, %u method(s)", prime_client_mode_name(c->mode),
             (unsigned)c->nmethods);
    client_log(c, msg);
    *out = c;
    return PRIME_OK;
}

void prime_client_close(prime_client_t *c)
{
    if (c)
        release(c);
}

prime_client_mode_t prime_client_mode(const prime_client_t *c)
{
    return c->mode;
}

const char *prime_client_mode_name(prime_client_mode_t m)
{
    switch (m) {
    case PRIME_CLIENT_RESIDENT:
        return "PrimeDxe (resident)";
    case PRIME_CLIENT_LOADED:
        return "PrimeDxe (loaded)";
    default:
        return "static";
    }
}

uint32_t prime_client_method_count(const prime_client_t *c)
{
    return c->nmethods;
}

prime_status_t prime_client_method_info(const prime_client_t *c, uint32_t index,
                                        prime_method_info_t *info)
{
    if (index >= c->nmethods)
        return PRIME_E_NOT_FOUND;
    *info = c->methods[index];
    return PRIME_OK;
}

/* ------------------------------------------------------------ changes */

static prime_status_t result(EFI_STATUS s, UINT32 r, uint32_t *out)
{
    if (out)
        *out = EFI_ERROR(s) ? 0 : r;
    return from_efi(s);
}

prime_status_t prime_client_set_method(prime_client_t *c, uint32_t index, uint32_t *out)
{
    UINT32 r = 0;
    EFI_STATUS s = c->p->SetMethod(c->p, c->ctx, index, &r);
    return result(s, r, out);
}

prime_status_t prime_client_set_enabled(prime_client_t *c, bool enabled, uint32_t *out)
{
    UINT32 r = 0;
    EFI_STATUS s = c->p->SetEnabled(c->p, c->ctx, enabled ? TRUE : FALSE, &r);
    return result(s, r, out);
}

prime_status_t prime_client_process_key(prime_client_t *c, const prime_key_event_t *ev,
                                        uint32_t *out)
{
    EFI_PRIME_KEY_EVENT k;
    k.Size = sizeof(k);
    k.Key = ev->key;
    k.Modifiers = ev->mods;
    k.Code = ev->code;
    k.Text = ev->text;
    k.Action = ev->action;
    if (k.Action == PRIME_ACTION_PUNCT_TOGGLE && c->p->Revision < EFI_PRIME_REVISION_PUNCT)
        k.Action = PRIME_ACTION_NONE;
    k.Flags = ev->flags;
    UINT32 r = 0;
    EFI_STATUS s = c->p->ProcessKey(c->p, c->ctx, &k, &r);
    return result(s, r, out);
}

prime_status_t prime_client_select_candidate(prime_client_t *c, uint32_t index, uint32_t *out)
{
    UINT32 r = 0;
    EFI_STATUS s = c->p->SelectCandidate(c->p, c->ctx, index, &r);
    return result(s, r, out);
}

prime_status_t prime_client_highlight_candidate(prime_client_t *c, uint32_t index, uint32_t *out)
{
    UINT32 r = 0;
    EFI_STATUS s = c->p->HighlightCandidate(c->p, c->ctx, index, &r);
    return result(s, r, out);
}

prime_status_t prime_client_resize_segment(prime_client_t *c, int delta, uint32_t *out)
{
    UINT32 r = 0;
    EFI_STATUS s = c->p->ResizeSegment(c->p, c->ctx, delta, &r);
    return result(s, r, out);
}

prime_status_t prime_client_commit(prime_client_t *c, uint32_t *out)
{
    UINT32 r = 0;
    EFI_STATUS s = c->p->Commit(c->p, c->ctx, &r);
    return result(s, r, out);
}

prime_status_t prime_client_reset(prime_client_t *c, uint32_t *out)
{
    UINT32 r = 0;
    EFI_STATUS s = c->p->Reset(c->p, c->ctx, &r);
    return result(s, r, out);
}

/* ------------------------------------------------------------ queries */

void prime_client_get_state(prime_client_t *c, prime_state_t *out)
{
    EFI_PRIME_STATE s;
    memset(out, 0, sizeof(*out));
    memset(&s, 0, sizeof(s));
    s.Size = sizeof(s);
    if (EFI_ERROR(c->p->GetState(c->p, c->ctx, &s))) {
        out->method = PRIME_METHOD_NONE;
        out->page_size = 5;
        out->commit_pending = c->commit_len;
        return;
    }
    out->enabled = (s.Flags & EFI_PRIME_STATE_ENABLED) != 0;
    out->composing = (s.Flags & EFI_PRIME_STATE_COMPOSING) != 0;
    out->has_punct = (s.Flags & EFI_PRIME_STATE_HAS_PUNCT) != 0;
    out->ascii_punct = (s.Flags & EFI_PRIME_STATE_ASCII_PUNCT) != 0;
    out->method = s.Method;
    out->candidate_count = s.CandidateCount;
    out->page_size = s.PageSize ? s.PageSize : 5;
    out->page_start = s.PageStart;
    out->highlight = s.Highlight;
    out->segment_count = s.SegmentCount;
    out->focus_segment = s.FocusSegment;
    out->cursor = s.Cursor;
    out->commit_pending = (size_t)s.CommitPending + c->commit_len;
}

const char *prime_client_preedit(prime_client_t *c, size_t *len)
{
    EFI_STATUS status;
    FETCH(c, &c->preedit, c->p->GetPreedit(c->p, c->ctx, &size_, c->preedit.p));
    if (EFI_ERROR(status) || !c->preedit.p) {
        *len = 0;
        return "";
    }
    *len = c->list_len;
    return c->preedit.p;
}

static const EFI_PRIME_LIST *fetch_segments(prime_client_t *c)
{
    EFI_STATUS status;
    FETCH(c, &c->segments, c->p->GetSegments(c->p, c->ctx, &size_, c->segments.p));
    if (EFI_ERROR(status))
        return NULL;
    return list_header(c->segments.p, c->list_len, sizeof(EFI_PRIME_SEGMENT));
}

prime_status_t prime_client_get_segments(prime_client_t *c, prime_segment_t *out, uint32_t *count)
{
    uint32_t cap = *count;
    const EFI_PRIME_LIST *h = fetch_segments(c);
    *count = 0;
    if (!h)
        return PRIME_E_NOMEM;
    *count = h->Count;
    if (cap < h->Count)
        return PRIME_E_BUFFER_TOO_SMALL;
    for (uint32_t i = 0; i < h->Count; i++) {
        const EFI_PRIME_SEGMENT *s = list_entry(h, i);
        out[i].start = s->Start;
        out[i].length = s->Length;
        out[i].status = s->Status;
    }
    return PRIME_OK;
}

prime_status_t prime_client_get_reading_ranges(prime_client_t *c, prime_reading_range_t *out,
                                               uint32_t *count)
{
    uint32_t cap = *count;
    const EFI_PRIME_LIST *h = fetch_segments(c);
    *count = 0;
    if (!h)
        return PRIME_E_NOMEM;
    uint32_t n = 0;
    for (uint32_t i = 0; i < h->Count; i++) {
        const EFI_PRIME_SEGMENT *s = list_entry(h, i);
        if (s->ReadingEnd)
            n = h->Count;
    }
    *count = n;
    if (cap < n)
        return PRIME_E_BUFFER_TOO_SMALL;
    for (uint32_t i = 0; i < n; i++) {
        const EFI_PRIME_SEGMENT *s = list_entry(h, i);
        out[i].begin = s->ReadingBegin;
        out[i].end = s->ReadingEnd;
    }
    return PRIME_OK;
}

uint32_t prime_client_get_candidates(prime_client_t *c, uint32_t first, prime_candidate_t *out,
                                     uint32_t max)
{
    EFI_STATUS status;
    FETCH(c, &c->candidates,
          c->p->GetCandidates(c->p, c->ctx, first, max, &size_, c->candidates.p));
    if (EFI_ERROR(status))
        return 0;
    size_t len = c->list_len;
    const EFI_PRIME_LIST *h = list_header(c->candidates.p, len, sizeof(EFI_PRIME_CANDIDATE));
    if (!h)
        return 0;
    uint32_t n = h->Count < max ? h->Count : max;
    for (uint32_t i = 0; i < n; i++) {
        const EFI_PRIME_CANDIDATE *k = list_entry(h, i);
        if (!string_ok(k->Text, len) || !string_ok(k->Comment, len))
            return i;
        out[i].text = (const char *)c->candidates.p + k->Text.Offset;
        out[i].text_len = k->Text.Length;
        out[i].comment = (const char *)c->candidates.p + k->Comment.Offset;
        out[i].comment_len = k->Comment.Length;
    }
    return n;
}

/* Move the context's commit text behind what the client already holds. */
static prime_status_t take_commit(prime_client_t *c)
{
    for (int tries = 0; tries < 4; tries++) {
        UINTN size = c->commit.cap - c->commit_len;
        char *at = c->commit.p ? (char *)c->commit.p + c->commit_len : NULL;
        EFI_STATUS s = c->p->TakeCommit(c->p, c->ctx, &size, (CHAR8 *)at);
        if (s == EFI_BUFFER_TOO_SMALL) {
            if (!grow(c, &c->commit, c->commit_len + size, c->commit_len))
                return PRIME_E_NOMEM; /* stays in the context */
            continue;
        }
        if (!EFI_ERROR(s))
            c->commit_len += size;
        return from_efi(s);
    }
    return PRIME_E_BUFFER_TOO_SMALL;
}

prime_status_t prime_client_read_commit(prime_client_t *c, const char **text, size_t *len)
{
    prime_status_t st = take_commit(c);
    *len = st == PRIME_OK ? c->commit_len : 0;
    *text = *len ? c->commit.p : "";
    return st;
}

const char *prime_client_peek_commit(prime_client_t *c, size_t *len)
{
    take_commit(c);
    *len = c->commit_len;
    return c->commit_len ? c->commit.p : "";
}

void prime_client_consume_commit(prime_client_t *c, size_t len)
{
    if (len >= c->commit_len) {
        c->commit_len = 0;
        return;
    }
    memmove(c->commit.p, (char *)c->commit.p + len, c->commit_len - len);
    c->commit_len -= len;
}
