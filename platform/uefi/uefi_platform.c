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
static void restore_console(void);

/* ------------------------------------------------------------- logging --- */

void prime_platform_log_sink(const char *line, size_t len)
{
    if (!g_graphics_active)
        prime_libc_console_write(line, len);
}

void prime_platform_fatal(const char *msg)
{
    restore_console();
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

/* GOP owns the hardware surface. LVGL draws only a strip of the image, even
 * when the firmware starts us in an 8K mode without a linear framebuffer. */
static struct {
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop;
    UINT32 original;
    prime_display_mode_t *modes;
    int count;
    lv_display_t *disp;
    void *buffer;
    uint32_t rows;
    lv_indev_t *mouse, *tablet;
    lv_obj_t *cursor;
    EFI_HANDLE *absolute;
    UINTN absolute_count;
    lv_point_t point;
    lv_indev_state_t pressed;
    bool blt_failed;
} screen;

static bool usable(const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info, UINTN size)
{
    /* LVGL's image header has a 16-bit byte stride. */
    return info && size >= sizeof(*info) && (UINT32)info->PixelFormat < PixelFormatMax &&
           info->HorizontalResolution >= 320 && info->HorizontalResolution <= UINT16_MAX / 4 &&
           info->VerticalResolution >= 240 && info->VerticalResolution <= 16384 &&
           lv_draw_buf_width_to_stride(info->HorizontalResolution, LV_COLOR_FORMAT_XRGB8888)
               <= UINT16_MAX;
}

static int compare_modes(const void *a, const void *b)
{
    const prime_display_mode_t *x = a, *y = b;
    return x->width != y->width ? x->width - y->width : x->height - y->height;
}

static int find_mode(int32_t w, int32_t h)
{
    for (int i = 0; i < screen.count; i++)
        if (screen.modes[i].width == w && screen.modes[i].height == h)
            return i;
    return -1;
}

static int current_mode(void)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *mode = screen.gop->Mode;
    if (!mode || !usable(mode->Info, mode->SizeOfInfo))
        return -1;
    return find_mode((int32_t)mode->Info->HorizontalResolution,
                     (int32_t)mode->Info->VerticalResolution);
}

static bool enumerate_modes(void)
{
    EFI_HANDLE handle = lv_uefi_display_get_active();
    if (!handle)
        handle = lv_uefi_display_get_any();
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    if (!handle || g_bs->HandleProtocol(handle, &guid_gop, (VOID **)&gop) != EFI_SUCCESS ||
        !gop || !gop->Mode || !gop->Mode->Info || !gop->Mode->MaxMode)
        return false;

    /* Bound both allocation and work on malformed firmware tables. Keep
     * the actual mode even if QueryMode fails or returns duplicate sizes. */
    UINT32 limit = gop->Mode->MaxMode;
    if (limit > 4096)
        limit = 4096;
    screen.modes = calloc(limit + 1, sizeof(*screen.modes));
    if (!screen.modes)
        return false;
    screen.gop = gop;
    screen.original = gop->Mode->Mode;
    for (UINT32 i = 0; i <= limit; i++) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN size = 0;
        UINT32 id = i == 0 ? screen.original : i - 1;
        if (!i) {
            info = gop->Mode->Info;
            size = gop->Mode->SizeOfInfo;
        } else if (gop->QueryMode(gop, id, &size, &info) != EFI_SUCCESS) {
            continue;
        }
        if (usable(info, size)) {
            int32_t w = (int32_t)info->HorizontalResolution;
            int32_t h = (int32_t)info->VerticalResolution;
            if (find_mode(w, h) < 0)
                screen.modes[screen.count++] = (prime_display_mode_t){ w, h, id };
        }
        if (i && info)
            g_bs->FreePool(info);
    }
    qsort(screen.modes, (size_t)screen.count, sizeof(*screen.modes), compare_modes);
    return true;
}

int prime_platform_display_modes(const prime_display_mode_t **modes, int *current)
{
    if (!screen.gop)
        enumerate_modes();
    *modes = screen.modes;
    *current = screen.gop ? current_mode() : -1;
    return screen.count;
}

static void flush_strip(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = screen.gop;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = gop->Mode ? gop->Mode->Info : NULL;
    UINTN w = (UINTN)lv_area_get_width(area), h = (UINTN)lv_area_get_height(area);
    UINTN stride = lv_draw_buf_width_to_stride((uint32_t)w, LV_COLOR_FORMAT_XRGB8888);
    if (!info || area->x1 < 0 || area->y1 < 0 || (UINT32)area->x2 >= info->HorizontalResolution ||
        (UINT32)area->y2 >= info->VerticalResolution ||
        gop->Blt(gop, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)pixels, EfiBltBufferToVideo, 0, 0,
                 (UINTN)area->x1, (UINTN)area->y1, w, h, stride) != EFI_SUCCESS) {
        if (!screen.blt_failed)
            prime_platform_log("GOP: Blt failed");
        screen.blt_failed = true;
    }
    lv_display_flush_ready(disp);
}

static void bind_mode(int index)
{
    const prime_display_mode_t *m = &screen.modes[index];
    uint32_t stride = lv_draw_buf_width_to_stride((uint32_t)m->width, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_resolution(screen.disp, m->width, m->height);
    lv_display_set_buffers(screen.disp, screen.buffer, NULL, stride * screen.rows,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_obj_invalidate(lv_layer_sys());
}

/* The LVGL UEFI absolute driver truncates (pixels * 256 / range)
 * before multiplying. For a 65536-unit tablet at 800x600 that makes
 * the last 88 rows unreachable. Scale once, using the current mode. */
static EFI_GUID guid_absolute = EFI_ABSOLUTE_POINTER_PROTOCOL_GUID;

static int32_t absolute_pixel(UINT64 value, UINT64 min, UINT64 max, int32_t pixels)
{
    if (value <= min)
        return 0;
    if (value >= max)
        return pixels - 1;
    UINT64 delta = value - min, range = max - min;
    while (range > UINT32_MAX) {
        delta >>= 1;
        range >>= 1;
    }
    return (int32_t)((delta * (UINT32)(pixels - 1) + range / 2) / range);
}

static void tablet_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    for (UINTN i = 0; i < screen.absolute_count; i++) {
        EFI_ABSOLUTE_POINTER_PROTOCOL *p = NULL;
        EFI_ABSOLUTE_POINTER_STATE state;
        if (g_bs->HandleProtocol(screen.absolute[i], &guid_absolute, (VOID **)&p) != EFI_SUCCESS ||
            !p || !p->Mode || p->GetState(p, &state) != EFI_SUCCESS)
            continue;
        const EFI_ABSOLUTE_POINTER_MODE *m = p->Mode;
        if (m->AbsoluteMaxX <= m->AbsoluteMinX || m->AbsoluteMaxY <= m->AbsoluteMinY)
            continue;
        screen.point.x = absolute_pixel(state.CurrentX, m->AbsoluteMinX, m->AbsoluteMaxX,
                                        lv_display_get_horizontal_resolution(screen.disp));
        screen.point.y = absolute_pixel(state.CurrentY, m->AbsoluteMinY, m->AbsoluteMaxY,
                                        lv_display_get_vertical_resolution(screen.disp));
        screen.pressed = state.ActiveButtons & EFI_ABSP_TouchActive ? LV_INDEV_STATE_PRESSED
                                                                   : LV_INDEV_STATE_RELEASED;
        break;
    }
    data->point = screen.point;
    data->state = screen.pressed;
}

void prime_platform_pointer_create(lv_obj_t *cursor)
{
    /* Drop cached relative scale factors and pending presses on mode changes. */
    lv_indev_delete(screen.mouse);
    lv_indev_delete(screen.tablet);
    screen.cursor = cursor;
    screen.mouse = lv_uefi_simple_pointer_indev_create(NULL);
    if (screen.mouse) {
        lv_uefi_simple_pointer_indev_add_all(screen.mouse);
        if (cursor)
            lv_indev_set_cursor(screen.mouse, cursor);
    }
    screen.tablet = NULL;
    screen.point = (lv_point_t){ 0, 0 };
    screen.pressed = LV_INDEV_STATE_RELEASED;
    if (!screen.absolute && g_bs->LocateHandleBuffer(ByProtocol, &guid_absolute, NULL,
                                                     &screen.absolute_count,
                                                     &screen.absolute) != EFI_SUCCESS)
        return;
    screen.tablet = lv_indev_create();
    if (screen.tablet) {
        lv_indev_set_type(screen.tablet, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(screen.tablet, tablet_read);
        if (cursor)
            lv_indev_set_cursor(screen.tablet, cursor);
    }
}

static bool set_mode(int index)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = screen.gop;
    const prime_display_mode_t *m = &screen.modes[index];
    EFI_STATUS status = gop->SetMode(gop, m->id);
    if (status != EFI_SUCCESS || current_mode() != index) {
        prime_platform_log("GOP: SetMode %u (%dx%d) failed: 0x%llx", m->id, (int)m->width,
                           (int)m->height, (unsigned long long)status);
        return false;
    }
    return true;
}

bool prime_platform_display_switch(int index)
{
    if (!screen.disp || index < 0 || index >= screen.count)
        return false;
    int old = current_mode();
    if (index == old)
        return true;
    if (old < 0)
        return false;
    if (set_mode(index)) {
        bind_mode(index);
        screen.blt_failed = false;
        lv_refr_now(screen.disp);
        if (!screen.blt_failed) {
            prime_platform_pointer_create(screen.cursor);
            return true;
        }
    }
    if (current_mode() != old)
        set_mode(old);
    int actual = current_mode();
    if (actual >= 0) {
        bind_mode(actual);
        prime_platform_pointer_create(screen.cursor);
    }
    return false;
}

lv_display_t *prime_platform_display_create(int32_t width, int32_t height)
{
    const prime_display_mode_t *modes;
    int current;
    int n = prime_platform_display_modes(&modes, &current);
    if (!n) {
        prime_platform_log("no usable GOP mode");
        return NULL;
    }
    /* Reserve the widest strip once. Switching and reverting need no new
     * drawing storage. Use fewer lines if boot services memory is tight. */
    uint32_t stride = lv_draw_buf_width_to_stride((uint32_t)modes[n - 1].width,
                                                 LV_COLOR_FORMAT_XRGB8888);
    for (screen.rows = 64; screen.rows; screen.rows /= 2) {
        screen.buffer = malloc(stride * screen.rows);
        if (screen.buffer)
            break;
    }
    if (!screen.buffer)
        return NULL;

    int target = find_mode(width, height);
    if (width > 0 && height > 0 && target < 0)
        prime_platform_log("GOP: mode %dx%d not available", (int)width, (int)height);
    if (g_st->ConOut) {
        g_st->ConOut->EnableCursor(g_st->ConOut, FALSE);
        g_st->ConOut->ClearScreen(g_st->ConOut);
    }
    g_graphics_active = true;
    if (target >= 0 && target != current && !set_mode(target) && current >= 0 &&
        current_mode() != current)
        set_mode(current);
    current = current_mode();
    if (current < 0) {
        /* An unrepresentable firmware default must not reach LVGL. */
        int fallback = find_mode(1024, 768);
        if (fallback < 0 || !set_mode(fallback)) {
            for (int i = 0; i < n; i++)
                if (set_mode(i))
                    break;
        }
        current = current_mode();
        if (current < 0)
            return NULL;
    }
    screen.disp = lv_display_create(modes[current].width, modes[current].height);
    if (screen.disp) {
        lv_display_set_color_format(screen.disp, LV_COLOR_FORMAT_XRGB8888);
        lv_display_set_flush_cb(screen.disp, flush_strip);
        bind_mode(current);
    }
    return screen.disp;
}

/* ---------------------------------------------------------- entry point --- */

static void restore_console(void)
{
    bool failed = screen.gop && screen.gop->Mode && screen.gop->Mode->Mode != screen.original &&
                  screen.gop->SetMode(screen.gop, screen.original) != EFI_SUCCESS;
    if (g_graphics_active && g_st->ConOut) {
        g_st->ConOut->SetAttribute(g_st->ConOut, EFI_TEXT_ATTR(EFI_LIGHTGRAY, EFI_BLACK));
        g_st->ConOut->ClearScreen(g_st->ConOut);
        g_st->ConOut->EnableCursor(g_st->ConOut, TRUE);
    }
    g_graphics_active = false;
    if (failed)
        prime_platform_log("GOP: cannot restore original mode");
    if (screen.absolute)
        g_bs->FreePool(screen.absolute);
    free(screen.buffer);
    free(screen.modes);
    memset(&screen, 0, sizeof(screen));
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
