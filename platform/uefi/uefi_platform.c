/* SPDX-License-Identifier: MPL-2.0 */
/* UEFI platform back end: entry point, time, files, keyboard, display. */
#include "prime_efi.h"

#include <prime_libc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime_platform_lv.h"
#include "prime_platform_internal.h"
#include "prime_utf8.h"
#include "uefi_key_translate.h"

static EFI_HANDLE g_image;
static EFI_SYSTEM_TABLE *g_st;
static EFI_BOOT_SERVICES *g_bs;

static EFI_GUID guid_loaded_image = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID guid_simple_fs = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID guid_file_info = EFI_FILE_INFO_ID;
static EFI_GUID guid_text_input_ex = EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL_GUID;
static EFI_GUID guid_gop = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
static EFI_GUID guid_timestamp = EFI_TIMESTAMP_PROTOCOL_GUID;

/* Graphics started: stop echoing the log to ConOut (it would draw over GOP). */
static bool g_graphics_active;

/* ------------------------------------------------------------- logging --- */

void prime_platform_log_sink(const char *line, size_t len)
{
    if (!g_graphics_active)
        prime_libc_console_write(line, len);
}

void prime_platform_fatal(const char *msg)
{
    g_graphics_active = false;
    if (g_st && g_st->ConOut) {
        g_st->ConOut->SetAttribute(g_st->ConOut, EFI_TEXT_ATTR(EFI_LIGHTRED, EFI_BLACK));
        g_st->ConOut->ClearScreen(g_st->ConOut);
    }
    char tail[2048];
    prime_platform_log_tail(tail, sizeof(tail));
    fputs(tail, stderr);
    fprintf(stderr, "\nPRIME fatal error: %s\nPress any key to exit.\n", msg);
    if (g_st && g_st->ConIn) {
        UINTN idx;
        EFI_INPUT_KEY key;
        g_bs->WaitForEvent(1, &g_st->ConIn->WaitForKey, &idx);
        g_st->ConIn->ReadKeyStroke(g_st->ConIn, &key);
    }
    exit(EXIT_FAILURE);
}

const char *prime_platform_name(void)
{
    return "uefi";
}

/* ---------------------------------------------------------------- time --- */

static EFI_TIMESTAMP_PROTOCOL *g_timestamp;
static uint64_t g_tick_freq; /* counts per second */
static uint64_t g_tick_base;

static uint64_t read_counter(void)
{
    if (g_timestamp)
        return g_timestamp->GetTimestamp();
#if defined(__x86_64__)
    return __builtin_ia32_rdtsc();
#elif defined(__aarch64__)
    uint64_t v;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(v));
    return v;
#else
#error "unsupported architecture"
#endif
}

static void time_init(void)
{
    EFI_TIMESTAMP_PROPERTIES props;

    if (g_bs->LocateProtocol(&guid_timestamp, NULL, (VOID **)&g_timestamp) == EFI_SUCCESS &&
        g_timestamp->GetProperties(&props) == EFI_SUCCESS && props.Frequency >= 1000 &&
        props.EndValue == ~(UINT64)0) {
        g_tick_freq = props.Frequency;
    } else {
        g_timestamp = NULL;
#if defined(__aarch64__)
        uint64_t f;
        __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
        g_tick_freq = f;
#endif
        if (g_tick_freq < 1000) {
            /* Calibrate the free-running counter against Stall(). */
            uint64_t t0 = read_counter();
            g_bs->Stall(20000);
            uint64_t t1 = read_counter();
            g_tick_freq = (t1 - t0) * 50;
            if (g_tick_freq < 1000)
                g_tick_freq = 1000;
        }
    }
    g_tick_base = read_counter();
}

uint32_t prime_platform_ticks_ms(void)
{
    uint64_t d = read_counter() - g_tick_base;
    return (uint32_t)((d / g_tick_freq) * 1000u + (d % g_tick_freq) * 1000u / g_tick_freq);
}

/* ---------------------------------------------------------------- files --- */

static EFI_FILE_PROTOCOL *g_root;
static CHAR16 g_data_dir[256]; /* "\EFI\PRIME" (no trailing backslash) */

static void files_init(void)
{
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;

    if (g_bs->HandleProtocol(g_image, &guid_loaded_image, (VOID **)&li) != EFI_SUCCESS || !li)
        return;

    /* Concatenate the file-path nodes of the image path. */
    size_t n = 0;
    EFI_DEVICE_PATH_PROTOCOL *dp = li->FilePath;
    while (dp && !(dp->Type == END_DEVICE_PATH_TYPE)) {
        size_t len = (size_t)dp->Length[0] | (size_t)dp->Length[1] << 8;
        if (len < sizeof(*dp))
            break;
        if (dp->Type == MEDIA_DEVICE_PATH && dp->SubType == MEDIA_FILEPATH_DP) {
            const CHAR16 *p = ((FILEPATH_DEVICE_PATH *)dp)->PathName;
            size_t chars = (len - sizeof(*dp)) / sizeof(CHAR16);
            for (size_t i = 0; i < chars && p[i]; i++) {
                if (n > 0 && g_data_dir[n - 1] == L'\\' && p[i] == L'\\')
                    continue;
                if (n + 1 >= sizeof(g_data_dir) / sizeof(g_data_dir[0]))
                    return;
                g_data_dir[n++] = p[i];
            }
        }
        dp = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)dp + len);
    }
    g_data_dir[n] = 0;
    /* Strip the file name. */
    while (n > 0 && g_data_dir[n - 1] != L'\\')
        n--;
    if (n > 0)
        n--;
    g_data_dir[n] = 0;

    if (g_bs->HandleProtocol(li->DeviceHandle, &guid_simple_fs, (VOID **)&fs) != EFI_SUCCESS || !fs)
        return;
    if (fs->OpenVolume(fs, &g_root) != EFI_SUCCESS)
        g_root = NULL;
}

/* Data-root relative (or volume-absolute with a leading '/' or '\') UTF-8
 * path -> UEFI path. */
static bool uefi_path(const char *path, CHAR16 *name, size_t size)
{
    size_t n = 0;
    if (path[0] != '/' && path[0] != '\\') {
        for (size_t i = 0; g_data_dir[i]; i++) {
            if (n + 2 >= size)
                return false;
            name[n++] = g_data_dir[i];
        }
        name[n++] = L'\\';
    }
    for (size_t i = 0, len = strlen(path); i < len;) {
        uint32_t cp;
        i += prime_utf8_decode(path + i, len - i, &cp);
        if (n + (cp > 0xffff ? 2u : 1u) >= size)
            return false;
        if (cp > 0xffff) {
            cp -= 0x10000;
            name[n++] = (CHAR16)(0xd800 + (cp >> 10));
            name[n++] = (CHAR16)(0xdc00 + (cp & 0x3ff));
        } else {
            name[n++] = cp == '/' ? L'\\' : (CHAR16)cp;
        }
    }
    name[n] = 0;
    return true;
}

prime_status_t prime_platform_read_file(const char *path, void **data, size_t *size)
{
    CHAR16 name[512];
    EFI_FILE_PROTOCOL *f = NULL;

    *data = NULL;
    *size = 0;
    if (!g_root)
        return PRIME_E_UNSUPPORTED;
    if (!uefi_path(path, name, sizeof(name) / sizeof(name[0])))
        return PRIME_E_INVALID;

    EFI_STATUS opened = g_root->Open(g_root, &f, name, EFI_FILE_MODE_READ, 0);
    if (opened != EFI_SUCCESS)
        return opened == EFI_NOT_FOUND ? PRIME_E_NOT_FOUND : PRIME_E_IO;

    prime_status_t st = PRIME_E_IO;
    UINT8 info_buf[SIZE_OF_EFI_FILE_INFO + 512];
    UINTN info_size = sizeof(info_buf);
    if (f->GetInfo(f, &guid_file_info, &info_size, info_buf) != EFI_SUCCESS)
        goto out;
    UINT64 fsize = ((EFI_FILE_INFO *)info_buf)->FileSize;
    if (fsize > 0x40000000u) /* 1 GiB sanity limit */
        goto out;

    char *buf = malloc((size_t)fsize + 1);
    if (!buf) {
        st = PRIME_E_NOMEM;
        goto out;
    }
    size_t done = 0;
    while (done < fsize) {
        UINTN chunk = (UINTN)(fsize - done) > (1u << 20) ? (1u << 20) : (UINTN)(fsize - done);
        if (f->Read(f, &chunk, buf + done) != EFI_SUCCESS || chunk == 0) {
            free(buf);
            goto out;
        }
        done += chunk;
    }
    buf[fsize] = '\0';
    *data = buf;
    *size = (size_t)fsize;
    st = PRIME_OK;
out:
    f->Close(f);
    return st;
}

void prime_platform_free_file(void *data)
{
    free(data);
}

/*
 * Write in place and then set the file size: an existing file is never
 * deleted first, so a failed write cannot lose more than the new data.
 */
prime_status_t prime_platform_write_file(const char *path, const void *data, size_t size)
{
    CHAR16 name[512];
    EFI_FILE_PROTOCOL *f = NULL;

    if (!g_root)
        return PRIME_E_UNSUPPORTED;
    if (!uefi_path(path, name, sizeof(name) / sizeof(name[0])))
        return PRIME_E_INVALID;
    EFI_STATUS s = g_root->Open(g_root, &f, name,
                                EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
    if (s != EFI_SUCCESS)
        return s == EFI_NOT_FOUND ? PRIME_E_NOT_FOUND : PRIME_E_IO;

    prime_status_t st = PRIME_E_IO;
    const UINT8 *p = data;
    size_t done = 0;
    while (done < size) {
        UINTN chunk = size - done > (1u << 20) ? (1u << 20) : (UINTN)(size - done);
        if (f->Write(f, &chunk, (VOID *)(p + done)) != EFI_SUCCESS || chunk == 0)
            goto out;
        done += chunk;
    }
    UINT8 info_buf[SIZE_OF_EFI_FILE_INFO + 1024];
    UINTN info_size = sizeof(info_buf);
    if (f->GetInfo(f, &guid_file_info, &info_size, info_buf) != EFI_SUCCESS)
        goto out;
    EFI_FILE_INFO *info = (EFI_FILE_INFO *)info_buf;
    if (info->FileSize != size) {
        info->FileSize = size;
        if (f->SetInfo(f, &guid_file_info, info_size, info) != EFI_SUCCESS)
            goto out;
    }
    if (f->Flush(f) != EFI_SUCCESS)
        goto out;
    st = PRIME_OK;
out:
    f->Close(f);
    return st;
}

/* ------------------------------------------------------------ arguments --- */

#define MAX_ARGS 16
static char g_arg_buf[1024];
static const char *g_args[MAX_ARGS];
static uint32_t g_arg_count;

uint32_t prime_platform_arg_count(void)
{
    return g_arg_count;
}

const char *prime_platform_arg(uint32_t index)
{
    return index < g_arg_count ? g_args[index] : NULL;
}

/*
 * The UEFI Shell passes the whole command line as LoadOptions (CHAR16):
 * "fs0:\EFI\PRIME\Notepad.efi notes.md". Boot manager entries may pass
 * binary data, so only printable text is accepted, and the first word is
 * dropped when it names the image (*.efi).
 */
static void args_init(void)
{
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    if (g_bs->HandleProtocol(g_image, &guid_loaded_image, (VOID **)&li) != EFI_SUCCESS || !li ||
        !li->LoadOptions || li->LoadOptionsSize < 2 || (li->LoadOptionsSize & 1))
        return;
    const CHAR16 *s = li->LoadOptions;
    size_t len = li->LoadOptionsSize / 2;
    for (size_t i = 0; i < len && s[i]; i++) {
        if (s[i] < 0x20 && s[i] != L'\t')
            return;
    }

    size_t pos = 0, out = 0;
    bool first = true;
    while (pos < len && s[pos] && g_arg_count < MAX_ARGS) {
        while (pos < len && (s[pos] == L' ' || s[pos] == L'\t'))
            pos++;
        if (pos >= len || !s[pos])
            break;
        size_t start = out;
        bool quoted = s[pos] == L'"';
        if (quoted)
            pos++;
        while (pos < len && s[pos] && (quoted ? s[pos] != L'"' : (s[pos] != L' ' && s[pos] != L'\t'))) {
            if (out + 5 >= sizeof(g_arg_buf))
                return;
            out += prime_utf8_encode(s[pos], g_arg_buf + out);
            pos++;
        }
        if (quoted && pos < len && s[pos] == L'"')
            pos++;
        g_arg_buf[out++] = '\0';
        const char *arg = g_arg_buf + start;
        size_t alen = out - 1 - start;
        if (first && alen >= 4 && strncasecmp(arg + alen - 4, ".efi", 4) == 0) {
            out = start; /* the image itself */
        } else {
            g_args[g_arg_count++] = arg;
        }
        first = false;
    }
}

/* ------------------------------------------------------------- keyboard --- */

static EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL *g_tin_ex;
static EFI_SIMPLE_TEXT_INPUT_PROTOCOL *g_tin;
static EFI_EVENT g_key_event;
static EFI_EVENT g_timer_event;

static void keyboard_init(void)
{
    if (g_bs->HandleProtocol(g_st->ConsoleInHandle, &guid_text_input_ex, (VOID **)&g_tin_ex) !=
            EFI_SUCCESS)
        g_tin_ex = NULL;
    g_tin = g_st->ConIn;
    if (g_tin_ex)
        g_key_event = g_tin_ex->WaitForKeyEx;
    else if (g_tin)
        g_key_event = g_tin->WaitForKey;
    g_bs->CreateEvent(EVT_TIMER, 0, NULL, NULL, &g_timer_event);
}

const char *prime_platform_keyboard_backend(void)
{
    if (g_tin_ex)
        return "EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL";
    if (g_tin)
        return "EFI_SIMPLE_TEXT_INPUT_PROTOCOL";
    return "none";
}

bool prime_platform_poll_key(prime_key_event_t *ev)
{
    for (;;) {
        if (g_tin_ex) {
            EFI_KEY_DATA kd;
            EFI_STATUS s = g_tin_ex->ReadKeyStrokeEx(g_tin_ex, &kd);
            if (s == EFI_NOT_READY)
                return false;
            if (s != EFI_SUCCESS)
                return false;
            if (prime_uefi_translate_key(kd.Key.ScanCode, kd.Key.UnicodeChar,
                                         kd.KeyState.KeyShiftState, kd.KeyState.KeyToggleState,
                                         PRIME_KEY_SOURCE_UEFI_TEXT_INPUT_EX, ev))
                return true;
            /* Unusable keystroke (e.g. 0/0 without shift state): try the next one. */
            continue;
        }
        if (g_tin) {
            EFI_INPUT_KEY k;
            if (g_tin->ReadKeyStroke(g_tin, &k) != EFI_SUCCESS)
                return false;
            if (prime_uefi_translate_key(k.ScanCode, k.UnicodeChar, 0, 0,
                                         PRIME_KEY_SOURCE_UEFI_TEXT_INPUT, ev))
                return true;
            continue;
        }
        return false;
    }
}

void prime_platform_wait(uint32_t max_ms)
{
    EFI_EVENT events[2];
    UINTN count = 0, index;

    if (!g_timer_event) {
        g_bs->Stall((UINTN)max_ms * 1000u);
        return;
    }
    g_bs->SetTimer(g_timer_event, TimerRelative, (UINT64)max_ms * 10000u);
    events[count++] = g_timer_event;
    if (g_key_event)
        events[count++] = g_key_event;
    g_bs->WaitForEvent(count, events, &index);
    g_bs->SetTimer(g_timer_event, TimerCancel, 0);
}

/* -------------------------------------------------------------- display --- */

void *prime_lv_pool_alloc(size_t size)
{
    void *p = prime_libc_alloc_pages(size);
    if (!p)
        prime_platform_fatal("cannot allocate the LVGL memory pool");
    return p;
}

static void set_gop_mode(EFI_HANDLE handle, int32_t w, int32_t h)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;

    if (g_bs->HandleProtocol(handle, &guid_gop, (VOID **)&gop) != EFI_SUCCESS || !gop)
        return;
    if ((int32_t)gop->Mode->Info->HorizontalResolution == w &&
        (int32_t)gop->Mode->Info->VerticalResolution == h)
        return;
    for (UINT32 m = 0; m < gop->Mode->MaxMode; m++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info;
        UINTN size;
        if (gop->QueryMode(gop, m, &size, &info) != EFI_SUCCESS)
            continue;
        bool match = (int32_t)info->HorizontalResolution == w &&
                     (int32_t)info->VerticalResolution == h &&
                     info->PixelFormat != PixelBltOnly;
        g_bs->FreePool(info);
        if (match) {
            if (gop->SetMode(gop, m) == EFI_SUCCESS)
                prime_platform_log("GOP: switched to mode %u (%dx%d)", m, (int)w, (int)h);
            return;
        }
    }
    prime_platform_log("GOP: mode %dx%d not available", (int)w, (int)h);
}

lv_display_t *prime_platform_display_create(int32_t width, int32_t height)
{
    void *handle = lv_uefi_display_get_active();
    if (!handle)
        handle = lv_uefi_display_get_any();
    if (!handle) {
        prime_platform_log("no Graphics Output Protocol found");
        return NULL;
    }
    if (width > 0 && height > 0)
        set_gop_mode(handle, width, height);

    if (g_st->ConOut) {
        g_st->ConOut->EnableCursor(g_st->ConOut, FALSE);
        g_st->ConOut->ClearScreen(g_st->ConOut);
    }
    lv_display_t *disp = lv_uefi_display_create(handle);
    if (disp)
        g_graphics_active = true;
    return disp;
}

void prime_platform_pointer_create(lv_obj_t *cursor)
{
    lv_indev_t *i = lv_uefi_simple_pointer_indev_create(NULL);
    if (i) {
        lv_uefi_simple_pointer_indev_add_all(i);
        if (cursor)
            lv_indev_set_cursor(i, cursor);
    }
    i = lv_uefi_absolute_pointer_indev_create(NULL);
    if (i) {
        lv_uefi_absolute_pointer_indev_add_all(i);
        if (cursor)
            lv_indev_set_cursor(i, cursor);
    }
}

/* ---------------------------------------------------------- entry point --- */

static void restore_console(void)
{
    if (g_graphics_active && g_st->ConOut) {
        g_st->ConOut->SetAttribute(g_st->ConOut, EFI_TEXT_ATTR(EFI_LIGHTGRAY, EFI_BLACK));
        g_st->ConOut->ClearScreen(g_st->ConOut);
        g_st->ConOut->EnableCursor(g_st->ConOut, TRUE);
    }
    g_graphics_active = false;
}

static void exit_hook(int status)
{
    (void)status;
    restore_console();
}

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st)
{
    g_image = image;
    g_st = st;
    g_bs = st->BootServices;

    prime_libc_init(image, st);
    prime_libc_set_exit_hook(exit_hook);

    /* The boot manager arms a 5-minute watchdog for applications. */
    g_bs->SetWatchdogTimer(0, 0, 0, NULL);

    time_init();
    files_init();
    args_init();
    keyboard_init();
    prime_platform_log("PRIME %s (UEFI %s), keyboard: %s", PRIME_VERSION_STRING,
#if defined(__x86_64__)
                       "x64",
#else
                       "aa64",
#endif
                       prime_platform_keyboard_backend());
    {
        char dir[256];
        size_t n = 0;
        for (size_t i = 0; g_data_dir[i] && n + 4 < sizeof(dir); i++)
            n += prime_utf8_encode(g_data_dir[i], dir + n);
        dir[n] = '\0';
        prime_platform_log("data dir: %s%s", dir[0] ? dir : "\\", g_root ? "" : " (no file system)");
    }

    lv_uefi_init(image, st);
    lv_init();
    prime_platform_lv_setup();

    int rc = prime_app_main();

    lv_deinit();
    restore_console();
    return rc == 0 ? EFI_SUCCESS : EFI_ABORTED;
}
