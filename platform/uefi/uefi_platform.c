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
#include "uefi_base.h"
#include "uefi_key_translate.h"

static EFI_HANDLE g_image;
static EFI_SYSTEM_TABLE *g_st;
static EFI_BOOT_SERVICES *g_bs;

static EFI_GUID guid_loaded_image = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID guid_text_input_ex = EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL_GUID;
static EFI_GUID guid_gop = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
static EFI_GUID guid_hii_database = EFI_HII_DATABASE_PROTOCOL_GUID;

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

/* ---------------------------------------------------------- time, files --- */

uint32_t prime_platform_ticks_ms(void)
{
    return prime_uefi_ticks_ms();
}

prime_status_t prime_platform_read_asset(const char *path, void **data, size_t *size)
{
    return prime_uefi_read_asset(path, data, size, NULL);
}

prime_status_t prime_platform_read_file(const char *path, void **data, size_t *size)
{
    return prime_uefi_read_file(path, data, size);
}

void prime_platform_free_file(void *data)
{
    prime_uefi_free_file(data);
}

/* The handle is the firmware's EFI_FILE_PROTOCOL. */
prime_status_t prime_platform_file_open(const char *path, prime_platform_file_t **file,
                                        uint64_t *size)
{
    EFI_FILE_PROTOCOL *f;
    prime_status_t st = prime_uefi_open_file(path, &f, size);
    *file = (prime_platform_file_t *)f;
    return st;
}

prime_status_t prime_platform_file_read(prime_platform_file_t *file, uint64_t offset, void *buf,
                                        size_t len)
{
    return prime_uefi_read_at((EFI_FILE_PROTOCOL *)file, offset, buf, len);
}

void prime_platform_file_close(prime_platform_file_t *file)
{
    if (file)
        ((EFI_FILE_PROTOCOL *)file)->Close((EFI_FILE_PROTOCOL *)file);
}

prime_status_t prime_platform_write_file(const char *path, const void *data, size_t size)
{
    return prime_uefi_write_file(path, data, size);
}

prime_status_t prime_platform_replace_file(const char *path, const void *data, size_t size)
{
    return prime_uefi_replace_file(path, data, size);
}

prime_status_t prime_platform_restore_file(const char *path)
{
    return prime_uefi_restore_file(path);
}

void *prime_platform_efi_image(void)
{
    return g_image;
}

void *prime_platform_efi_system_table(void)
{
    return g_st;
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

/* Layout compensation (prime_layout.h). */
static prime_layout_t g_fw_layout;
static const prime_layout_t *g_kb_layout; /* NULL: off */
static const char *g_fw_layout_name = "off";
static prime_layout_state_t g_dead;
static prime_key_event_t g_pending; /* second event of a dead key that did not compose */
static bool g_has_pending;

/* The current keyboard layout of the HII database (EDK2 UsbKbDxe sets one). */
static bool load_hii_layout(prime_layout_t *out)
{
    EFI_HII_DATABASE_PROTOCOL *db;
    UINT16 len = 0;

    if (g_bs->LocateProtocol(&guid_hii_database, NULL, (VOID **)&db) != EFI_SUCCESS)
        return false;
    if (db->GetKeyboardLayout(db, NULL, &len, NULL) != EFI_BUFFER_TOO_SMALL || len == 0)
        return false;
    void *buf = malloc(len);
    if (!buf)
        return false;
    bool ok = db->GetKeyboardLayout(db, NULL, &len, buf) == EFI_SUCCESS &&
              prime_uefi_layout_from_hii(buf, len, out) == PRIME_OK;
    free(buf);
    return ok;
}

void prime_platform_set_keyboard_layout(const prime_layout_t *keyboard,
                                        prime_firmware_layout_t firmware)
{
    g_kb_layout = NULL;
    g_dead.dead = 0;
    g_has_pending = false;
    g_fw_layout_name = "off";
    if (!keyboard || firmware == PRIME_FIRMWARE_LAYOUT_OFF)
        return;
    if (firmware == PRIME_FIRMWARE_LAYOUT_AUTO && load_hii_layout(&g_fw_layout)) {
        g_fw_layout_name = "HII";
    } else {
        prime_layout_load_default(&g_fw_layout);
        g_fw_layout_name = "US (built-in)";
    }
    g_kb_layout = keyboard;
}

const char *prime_platform_firmware_layout_name(void)
{
    return g_fw_layout_name;
}

const prime_layout_t *prime_platform_firmware_layout(void)
{
    return g_kb_layout ? &g_fw_layout : NULL;
}

static bool read_key(prime_key_event_t *ev)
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

bool prime_platform_poll_key(prime_key_event_t *ev)
{
    if (g_has_pending) {
        *ev = g_pending;
        g_has_pending = false;
        return true;
    }
    while (read_key(ev)) {
        if (!g_kb_layout)
            return true;
        unsigned n = prime_layout_remap(&g_fw_layout, g_kb_layout, &g_dead, ev, &g_pending);
        if (n == 0)
            continue; /* dead key, or nothing on that level */
        g_has_pending = n == 2;
        return true;
    }
    return false;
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

    prime_uefi_base_init(image, st);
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
        const CHAR16 *d = prime_uefi_data_dir();
        for (size_t i = 0; d[i] && n + 4 < sizeof(dir); i++)
            n += prime_utf8_encode(d[i], dir + n);
        dir[n] = '\0';
        prime_platform_log("data dir: %s%s", dir[0] ? dir : "\\",
                           prime_uefi_has_files() ? "" : " (no file system)");
    }

    lv_uefi_init(image, st);
    lv_init();
    prime_platform_lv_setup();

    int rc = prime_app_main();

    lv_deinit();
    restore_console();
    return rc == 0 ? EFI_SUCCESS : EFI_ABORTED;
}
