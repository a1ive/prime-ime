/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PrimeTest.efi: checks PrimeDxe.efi and EFI_PRIME_PROTOCOL in firmware
 * (plan.md §6). Text console only: one PASS / FAIL line per check, then a
 * summary line.
 *
 *   PrimeTest.efi          connect like an application (locate the protocol
 *                          or load PrimeDxe.efi), protocol and unload checks
 *   PrimeTest.efi bench    profile configured methods and both bitmap fonts
 *   PrimeTest.efi learn    then learn a pick, unload the driver (saving the
 *                          user dictionary), load it again and check the pick
 *
 * Needs wubi86 in prime.ini; "learn" also [ime] learning = true.
 */
#include "prime_efi.h"

#include <prime_libc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime.h"
#include "prime_client.h"
#include "prime_protocol.h"
#include "prime_unifont.h"
#include "uefi_base.h"

static EFI_HANDLE g_image;
static EFI_SYSTEM_TABLE *g_st;
static EFI_BOOT_SERVICES *g_bs;
static EFI_GUID guid_prime = EFI_PRIME_PROTOCOL_GUID;
static EFI_GUID guid_loaded_image = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static prime_keymap_t g_km;
static void *g_ini;
static size_t g_ini_size;
static int g_pass, g_fail;

#define T(cond) check((cond), #cond, __LINE__)

static bool check(bool ok, const char *what, int line)
{
    printf("%s %d: %s\n", ok ? "PASS" : "FAIL", line, what);
    if (ok)
        g_pass++;
    else
        g_fail++;
    return ok;
}

/* ------------------------------------------------------- client host */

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

static prime_status_t h_read(void *u, const char *path, void **data, size_t *size)
{
    return prime_uefi_read_asset(path, data, size, u);
}

static void h_free_file(void *u, void *p)
{
    (void)u;
    prime_uefi_free_file(p);
}

static void h_log(void *u, const char *msg)
{
    (void)u;
    printf("  %s\n", msg);
}

static prime_status_t h_write(void *u, const char *path, const void *data, size_t size)
{
    (void)u;
    return prime_uefi_replace_file(path, data, size);
}

static prime_status_t h_write_restore(void *u, const char *path)
{
    (void)u;
    return prime_uefi_restore_file(path);
}

/* Connect as an application would; the client's context is closed again. */
static prime_client_mode_t connect(void)
{
    prime_client_config_t cfg = {
        .host = { NULL, h_alloc, h_free, h_read, h_free_file, h_log, h_write, h_write_restore },
        .ini = g_ini,
        .ini_len = g_ini_size,
        .ticks_ms = prime_uefi_ticks_ms,
        .efi_image = g_image,
        .efi_system_table = g_st,
    };
    prime_client_t *c;
    if (prime_client_open(&cfg, &c) != PRIME_OK)
        return (prime_client_mode_t)-1;
    prime_client_mode_t m = prime_client_mode(c);
    prime_client_close(c);
    return m;
}

static EFI_PRIME_PROTOCOL *locate(EFI_HANDLE *handle)
{
    UINTN n = 0;
    EFI_HANDLE *hs = NULL;
    EFI_PRIME_PROTOCOL *p = NULL;
    if (g_bs->LocateHandleBuffer(ByProtocol, &guid_prime, NULL, &n, &hs) != EFI_SUCCESS || !n)
        return NULL;
    *handle = hs[0];
    g_bs->FreePool(hs);
    if (g_bs->HandleProtocol(*handle, &guid_prime, (VOID **)&p) != EFI_SUCCESS)
        return NULL;
    return p;
}

/* ------------------------------------------------------------- input */

static EFI_PRIME_KEY_EVENT key(uint32_t ch)
{
    prime_key_event_t ev = { PRIME_KEY_CHAR, 0, ch, ch };
    prime_keymap_apply(&g_km, &ev);
    EFI_PRIME_KEY_EVENT k = { sizeof(k), ev.key, ev.mods, ev.code, ev.text, ev.action, ev.flags };
    return k;
}

static UINT32 type(EFI_PRIME_PROTOCOL *p, EFI_PRIME_CONTEXT c, const char *s)
{
    UINT32 all = 0;
    for (; *s; s++) {
        EFI_PRIME_KEY_EVENT k = key((uint8_t)*s);
        UINT32 r = 0;
        if (p->ProcessKey(p, c, &k, &r) != EFI_SUCCESS)
            return 0xffffffff;
        all |= r;
    }
    return all;
}

static uint32_t find_method(EFI_PRIME_PROTOCOL *p, const char *id)
{
    static UINT32 buf[2048];
    UINTN size = sizeof(buf);
    if (p->EnumMethods(p, &size, buf) != EFI_SUCCESS)
        return EFI_PRIME_METHOD_NONE;
    const EFI_PRIME_LIST *h = (const EFI_PRIME_LIST *)buf;
    for (UINT32 i = 0; i < h->Count; i++) {
        const EFI_PRIME_METHOD_INFO *m =
            (const EFI_PRIME_METHOD_INFO *)((UINT8 *)buf + h->Size + i * h->EntrySize);
        if (m->Id.Length == strlen(id) && !memcmp((char *)buf + m->Id.Offset, id, m->Id.Length))
            return i;
    }
    return EFI_PRIME_METHOD_NONE;
}

/* Candidate texts of [first, first + n), space separated. */
static const char *candidates(EFI_PRIME_PROTOCOL *p, EFI_PRIME_CONTEXT c, UINT32 n)
{
    static UINT32 buf[512];
    static char out[256];
    UINTN size = sizeof(buf);
    out[0] = 0;
    if (p->GetCandidates(p, c, 0, n, &size, buf) != EFI_SUCCESS)
        return out;
    const EFI_PRIME_LIST *h = (const EFI_PRIME_LIST *)buf;
    size_t len = 0;
    for (UINT32 i = 0; i < h->Count; i++) {
        const EFI_PRIME_CANDIDATE *k =
            (const EFI_PRIME_CANDIDATE *)((UINT8 *)buf + h->Size + i * h->EntrySize);
        if (len + k->Text.Length + 2 > sizeof(out))
            break;
        if (i)
            out[len++] = ' ';
        memcpy(out + len, (char *)buf + k->Text.Offset, k->Text.Length);
        len += k->Text.Length;
    }
    out[len] = 0;
    return out;
}

static EFI_PRIME_CONTEXT wubi_context(EFI_PRIME_PROTOCOL *p, uint32_t wubi)
{
    EFI_PRIME_CONTEXT c = NULL;
    UINT32 r;
    if (p->CreateContext(p, &c) != EFI_SUCCESS || p->SetMethod(p, c, wubi, &r) != EFI_SUCCESS ||
        p->SetEnabled(p, c, TRUE, &r) != EFI_SUCCESS)
        return NULL;
    return c;
}

/* ------------------------------------------------------------- checks */

static void run(bool learn)
{
    prime_client_mode_t mode = connect();
    printf("client mode: %s\n", mode == (prime_client_mode_t)-1 ? "failed"
                                                                : prime_client_mode_name(mode));
    if (!T(mode == PRIME_CLIENT_LOADED || mode == PRIME_CLIENT_RESIDENT))
        return;
    EFI_HANDLE handle;
    EFI_PRIME_PROTOCOL *p = locate(&handle);
    if (!T(p != NULL) || !T(EFI_PRIME_REVISION_MAJOR(p->Revision) == 1) ||
        !T(p->Size >= sizeof(EFI_PRIME_PROTOCOL)))
        return;
    uint32_t wubi = find_method(p, "wubi86");
    if (!T(wubi != EFI_PRIME_METHOD_NONE))
        return;

    EFI_PRIME_CONTEXT a = wubi_context(p, wubi), b = wubi_context(p, wubi);
    if (!T(a && b && a != b))
        return;
    T(type(p, a, "yyyy") == (EFI_PRIME_RESULT_CONSUMED | EFI_PRIME_RESULT_UPDATE));
    CHAR8 text[64];
    UINTN size = 0;
    T(p->GetPreedit(p, a, &size, NULL) == EFI_BUFFER_TOO_SMALL && size == 4);
    size = sizeof(text);
    T(p->GetPreedit(p, a, &size, text) == EFI_SUCCESS && size == 4 && !memcmp(text, "yyyy", 4));
    const char *list = candidates(p, a, 3);
    printf("  yyyy: %s\n", list);
    /* The second order is what an earlier "learn" run left behind. */
    T(strcmp(list, "言 方言 文言") == 0 || strcmp(list, "文言 方言 言") == 0);
    EFI_PRIME_STATE st;
    memset(&st, 0, sizeof(st));
    st.Size = sizeof(st);
    T(p->GetState(p, b, &st) == EFI_SUCCESS && !(st.Flags & EFI_PRIME_STATE_COMPOSING) &&
      st.Method == wubi && (st.Flags & EFI_PRIME_STATE_ENABLED));
    T(type(p, a, "2") & EFI_PRIME_RESULT_COMMIT);
    size = 3;
    T(p->TakeCommit(p, a, &size, text) == EFI_BUFFER_TOO_SMALL && size == 6);
    size = sizeof(text);
    T(p->TakeCommit(p, a, &size, text) == EFI_SUCCESS && size == 6 && !memcmp(text, "方言", 6));
    T(p->DestroyContext(p, b) == EFI_SUCCESS);
    T(p->ProcessKey(p, b, &(EFI_PRIME_KEY_EVENT){ sizeof(EFI_PRIME_KEY_EVENT), 1, 0, 'a', 'a' },
                    NULL) == EFI_INVALID_PARAMETER);

    /* The driver stays while a context exists. */
    T(g_bs->UnloadImage(handle) == EFI_ACCESS_DENIED);
    EFI_HANDLE again;
    T(locate(&again) == p && again == handle);

    if (!learn) {
        T(p->DestroyContext(p, a) == EFI_SUCCESS);
        return;
    }

    /* Learn 文言 for yyyy; the last context closing saves it. */
    T(type(p, a, "yyyy3") & EFI_PRIME_RESULT_COMMIT);
    size = sizeof(text);
    T(p->TakeCommit(p, a, &size, text) == EFI_SUCCESS && size == 6 && !memcmp(text, "文言", 6));
    T(type(p, a, "yyyy") != 0xffffffff);
    list = candidates(p, a, 3);
    printf("  yyyy after learning: %s\n", list);
    T(strcmp(list, "文言 方言 言") == 0);
    T(p->DestroyContext(p, a) == EFI_SUCCESS);
    void *data;
    size_t dsize;
    T(prime_uefi_read_file("user/wubi86.dict", &data, &dsize) == PRIME_OK && dsize > 32 &&
      !memcmp(data, "PRIMEUSR", 8));
    if (dsize)
        prime_uefi_free_file(data);
    T(prime_uefi_read_file("user/wubi86.dict" PRIME_TEMP_SUFFIX, &data, &dsize) ==
      PRIME_E_NOT_FOUND);

    /* Unload (no context left), then load it again from the ESP. */
    T(g_bs->UnloadImage(handle) == EFI_SUCCESS);
    T(locate(&again) == NULL);
    mode = connect();
    T(mode == PRIME_CLIENT_LOADED);
    p = locate(&handle);
    if (!T(p != NULL))
        return;
    a = wubi_context(p, wubi);
    T(a && type(p, a, "yyyy") != 0xffffffff);
    list = candidates(p, a, 3);
    printf("  yyyy after reloading: %s\n", list);
    T(strcmp(list, "文言 方言 言") == 0);
    T(p->DestroyContext(p, a) == EFI_SUCCESS);
}

/* Use a fresh engine per method. No resident cache, learning or writes.
 * Keep console output outside timed sections, even on a slow serial link. */
static void report(const char *name, prime_status_t st, const prime_asset_stats_t *io,
                   const prime_method_profile_t *p, uint32_t total)
{
    if (st != PRIME_OK) {
        printf("FAIL %s: %d\n", name, (int)st);
        g_fail++;
        return;
    }
    printf("%s %u B / %u reads  total=%u ms\n", name, io->bytes, io->reads, total);
    printf("  read=%u unpack=%u ", io->read_ms, io->unpack_ms);
    if (p->crc_checked)
        printf("crc=%u ", p->crc_ms);
    printf("validate=%u init=%u ms\n", p->validate_ms, p->init_ms);
    g_pass++;
}

static void bench(void)
{
    prime_asset_stats_t io;
    prime_host_t host = { &io, h_alloc, h_free, h_read, h_free_file, h_log };
    prime_engine_t *list;
    if (!T(g_ini && prime_engine_create(&host, &list) == PRIME_OK))
        return;
    T(prime_engine_load_config(list, g_ini, g_ini_size) == PRIME_OK);
    uint32_t count = prime_engine_method_count(list);
    T(count > 0);
    for (uint32_t i = 0; i < count; i++) {
        prime_method_info_t info;
        prime_engine_method_info(list, i, &info);
        prime_engine_t *e;
        prime_status_t st = prime_engine_create(&host, &e);
        if (st == PRIME_OK)
            st = prime_engine_load_method(e, info.id);
        prime_method_profile_t p = { prime_uefi_ticks_ms };
        memset(&io, 0, sizeof(io));
        uint32_t start = prime_uefi_ticks_ms();
        if (st == PRIME_OK)
            st = prime_engine_open_method_profiled(e, 0, &p);
        report(info.id, st, &io, &p, prime_uefi_ticks_ms() - start);
        prime_engine_destroy(e);
    }
    prime_engine_destroy(list);

    const char *fonts[] = { "fonts/unifont.bin", "fonts/unifont_jp.bin" };
    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        prime_method_profile_t p = { 0 };
        prime_unifont_data_t font;
        void *data;
        size_t size;
        uint32_t start = prime_uefi_ticks_ms();
        prime_status_t st = prime_uefi_read_asset(fonts[i], &data, &size, &io);
        uint32_t loaded = prime_uefi_ticks_ms();
        if (st == PRIME_OK)
            st = prime_unifont_open(&font, data, size);
        uint32_t end = prime_uefi_ticks_ms();
        p.validate_ms = end - loaded;
        report(fonts[i], st, &io, &p, end - start);
        prime_uefi_free_file(data);
    }
}

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st)
{
    g_image = image;
    g_st = st;
    g_bs = st->BootServices;
    prime_libc_init(image, st);
    prime_uefi_base_init(image, st);
    g_bs->SetWatchdogTimer(0, 0, 0, NULL);
    prime_keymap_load_default(&g_km, "uefi");
    if (prime_uefi_read_file("prime.ini", &g_ini, &g_ini_size) != PRIME_OK)
        g_ini = NULL;

    /* The Shell passes the whole command line, possibly with a full path. */
    bool learn = false, profile = false;
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    if (g_bs->HandleProtocol(image, &guid_loaded_image, (VOID **)&li) == EFI_SUCCESS && li &&
        li->LoadOptions) {
        const CHAR16 *s = li->LoadOptions;
        size_t n = li->LoadOptionsSize / sizeof(CHAR16);
        for (size_t i = 0; i + 5 <= n && !learn && !profile; i++) {
            if ((i && s[i - 1] != L' ' && s[i - 1] != L'\t') ||
                (i + 5 < n && s[i + 5] && s[i + 5] != L' ' && s[i + 5] != L'\t'))
                continue;
            learn = !memcmp(s + i, L"learn", 5 * sizeof(CHAR16));
            profile = !memcmp(s + i, L"bench", 5 * sizeof(CHAR16));
        }
    }
    printf("PrimeTest %s (%s)\n", PRIME_VERSION_STRING,
           profile ? "bench" : learn ? "learn" : "protocol");
    if (profile)
        bench();
    else
        run(learn);
    printf("PrimeTest: %d passed, %d failed\n", g_pass, g_fail);
    if (g_ini)
        prime_uefi_free_file(g_ini);
    return g_fail ? EFI_ABORTED : EFI_SUCCESS;
}
