/* SPDX-License-Identifier: MPL-2.0 */
/*
 * SDL3 desktop back end (Windows / Linux) for testing PRIME apps.
 *
 * Text input is never started (no SDL_StartTextInput), so the operating
 * system's own IME stays out of the way and PRIME sees raw keys, exactly as
 * under UEFI. Characters are derived from the active keyboard layout with
 * SDL_GetKeyFromScancode().
 */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <sys/stat.h>
#endif

#include "prime_ime.h"
#include "prime_platform_lv.h"
#include "prime_platform_internal.h"
#include "sdl_key_translate.h"

static SDL_Window *g_window;
static SDL_Renderer *g_renderer;
static SDL_Texture *g_texture;
static void *g_fb;
static int32_t g_w, g_h;
static int g_zoom = 1;
static int32_t g_req_w, g_req_h;
static char g_data_dir[1024];

/* ------------------------------------------------------------- logging --- */

void prime_platform_log_sink(const char *line, size_t len)
{
    fwrite(line, 1, len, stderr);
    fflush(stderr);
}

void prime_platform_fatal(const char *msg)
{
    fprintf(stderr, "PRIME fatal error: %s\n", msg);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "PRIME", msg, g_window);
    exit(EXIT_FAILURE);
}

const char *prime_platform_name(void)
{
    return "sdl";
}

const char *prime_platform_keyboard_backend(void)
{
    return "SDL3 keyboard events";
}

/* SDL reports the characters of the system's keyboard layout. */
void prime_platform_set_keyboard_layout(const prime_layout_t *keyboard,
                                        prime_firmware_layout_t firmware)
{
    (void)keyboard;
    (void)firmware;
}

const char *prime_platform_firmware_layout_name(void)
{
    return "system";
}

const prime_layout_t *prime_platform_firmware_layout(void)
{
    return NULL;
}

uint32_t prime_platform_ticks_ms(void)
{
    return (uint32_t)SDL_GetTicks();
}

/* ---------------------------------------------------------------- files --- */

static void full_path(const char *path, char *full, size_t size)
{
    bool absolute = path[0] == '/' || path[0] == '\\' ||
                    (path[0] && path[1] == ':' && (path[2] == '/' || path[2] == '\\'));
    snprintf(full, size, "%s%s", absolute ? "" : g_data_dir, path);
}

/* SDL_LoadFile reports open, read and allocation errors the same way. */
static bool path_missing(const char *path)
{
#ifdef _WIN32
    wchar_t wide[2048];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide,
                            sizeof(wide) / sizeof(*wide)))
        return false;
    if (GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES)
        return false;
    DWORD err = GetLastError();
    return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
#else
    struct stat info;
    return stat(path, &info) < 0 && (errno == ENOENT || errno == ENOTDIR);
#endif
}

prime_status_t prime_platform_read_asset(const char *path, void **data, size_t *size)
{
    return prime_platform_read_file(path, data, size);
}

prime_status_t prime_platform_read_file(const char *path, void **data, size_t *size)
{
    char full[2048];

    *data = NULL;
    *size = 0;
    full_path(path, full, sizeof(full));
    void *p = SDL_LoadFile(full, size); /* NUL-terminated, SDL_malloc'd */
    if (!p)
        return path_missing(full) ? PRIME_E_NOT_FOUND : PRIME_E_IO;
    *data = p;
    return PRIME_OK;
}

void prime_platform_free_file(void *data)
{
    SDL_free(data);
}

/* The handle is an SDL_IOStream. */
prime_status_t prime_platform_file_open(const char *path, prime_platform_file_t **file,
                                        uint64_t *size)
{
    char full[2048];

    *file = NULL;
    *size = 0;
    full_path(path, full, sizeof(full));
    SDL_IOStream *io = SDL_IOFromFile(full, "rb");
    if (!io)
        return path_missing(full) ? PRIME_E_NOT_FOUND : PRIME_E_IO;
    Sint64 n = SDL_GetIOSize(io);
    if (n < 0) {
        SDL_CloseIO(io);
        return PRIME_E_IO;
    }
    *file = (prime_platform_file_t *)io;
    *size = (uint64_t)n;
    return PRIME_OK;
}

prime_status_t prime_platform_file_read(prime_platform_file_t *file, uint64_t offset, void *buf,
                                        size_t len)
{
    SDL_IOStream *io = (SDL_IOStream *)file;
    if (offset > (uint64_t)INT64_MAX || SDL_SeekIO(io, (Sint64)offset, SDL_IO_SEEK_SET) < 0)
        return PRIME_E_IO;
    return SDL_ReadIO(io, buf, len) == len ? PRIME_OK : PRIME_E_IO;
}

void prime_platform_file_close(prime_platform_file_t *file)
{
    if (file)
        SDL_CloseIO((SDL_IOStream *)file);
}

prime_status_t prime_platform_write_file(const char *path, const void *data, size_t size)
{
    char full[2048];
    full_path(path, full, sizeof(full));
    return SDL_SaveFile(full, data, size) ? PRIME_OK : PRIME_E_IO;
}

prime_status_t prime_platform_replace_file(const char *path, const void *data, size_t size)
{
    char full[2048], temp[2048 + 8], dir[2048];
    full_path(path, full, sizeof(full));
    snprintf(temp, sizeof(temp), "%s%s", full, PRIME_TEMP_SUFFIX);
    /* A failed publish may have left only the temporary file. */
    if (path_missing(full) && !path_missing(temp) && !SDL_RenamePath(temp, full))
        return PRIME_E_IO;
    snprintf(dir, sizeof(dir), "%s", full);
    char *slash = strrchr(dir, '/'), *back = strrchr(dir, '\\');
    if (back > slash)
        slash = back;
    if (slash) {
        *slash = 0;
        SDL_CreateDirectory(dir);
    }
    if (!SDL_SaveFile(temp, data, size))
        return PRIME_E_IO;
    /* Replaces an existing file (MoveFileEx / rename). */
    return SDL_RenamePath(temp, full) ? PRIME_OK : PRIME_E_IO;
}

prime_status_t prime_platform_restore_file(const char *path)
{
    char full[2048], temp[2048 + 8];
    full_path(path, full, sizeof(full));
    snprintf(temp, sizeof(temp), "%s%s", full, PRIME_TEMP_SUFFIX);
    return SDL_RenamePath(temp, full) ? PRIME_OK : PRIME_E_IO;
}

void *prime_platform_efi_image(void)
{
    return NULL;
}

void *prime_platform_efi_system_table(void)
{
    return NULL;
}

#define MAX_ARGS 16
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

void *prime_lv_pool_alloc(size_t size)
{
    void *p = malloc(size);
    if (!p)
        prime_platform_fatal("cannot allocate the LVGL memory pool");
    return p;
}

/* --------------------------------------------------------------- events --- */

#define KEYQ_SIZE 128
static prime_key_event_t g_keyq[KEYQ_SIZE];
static unsigned g_keyq_head, g_keyq_tail;

static int32_t g_mouse_x, g_mouse_y;
static bool g_mouse_down;
static bool g_close_pending;

static void keyq_push(const prime_key_event_t *ev)
{
    unsigned next = (g_keyq_tail + 1) % KEYQ_SIZE;
    if (next == g_keyq_head)
        return; /* full: drop */
    g_keyq[g_keyq_tail] = *ev;
    g_keyq_tail = next;
}

static void present(void)
{
    if (!g_renderer || !g_texture)
        return;
    SDL_RenderClear(g_renderer);
    SDL_RenderTexture(g_renderer, g_texture, NULL, NULL);
    SDL_RenderPresent(g_renderer);
}

static void pump_events(void)
{
    SDL_Event e;

    while (!g_close_pending && SDL_PollEvent(&e)) {
        if (g_renderer)
            SDL_ConvertEventToRenderCoordinates(g_renderer, &e);
        switch (e.type) {
        case SDL_EVENT_QUIT:
            g_close_pending = true;
            break;
        case SDL_EVENT_KEY_DOWN: {
            prime_key_event_t ev;
            if (prime_sdl_translate_key(e.key.scancode, e.key.key, e.key.mod, e.key.raw,
                                        e.key.repeat, &ev))
                keyq_push(&ev);
            break;
        }
        case SDL_EVENT_MOUSE_MOTION:
            g_mouse_x = (int32_t)e.motion.x;
            g_mouse_y = (int32_t)e.motion.y;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button == SDL_BUTTON_LEFT) {
                g_mouse_down = e.button.down;
                g_mouse_x = (int32_t)e.button.x;
                g_mouse_y = (int32_t)e.button.y;
            }
            break;
        case SDL_EVENT_WINDOW_EXPOSED:
            present();
            break;
        default:
            break;
        }
    }
}

bool prime_platform_poll_key(prime_key_event_t *ev)
{
    pump_events();
    if (g_keyq_head == g_keyq_tail) {
        if (g_close_pending) {
            g_close_pending = false;
            prime_platform_request_close();
        }
        return false;
    }
    *ev = g_keyq[g_keyq_head];
    g_keyq_head = (g_keyq_head + 1) % KEYQ_SIZE;
    return true;
}

void prime_platform_wait(uint32_t max_ms)
{
    SDL_WaitEventTimeout(NULL, (Sint32)max_ms);
    pump_events();
}

/* -------------------------------------------------------------- display --- */

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    (void)area;
    (void)px_map;
    if (lv_display_flush_is_last(disp)) {
        SDL_UpdateTexture(g_texture, NULL, g_fb, (int)(g_w * 4));
        present();
    }
    lv_display_flush_ready(disp);
}

lv_display_t *prime_platform_display_create(int32_t width, int32_t height)
{
    if (g_req_w > 0 && g_req_h > 0) {
        width = g_req_w;
        height = g_req_h;
    }
    if (width <= 0 || height <= 0) {
        width = 1024;
        height = 768;
    }
    g_w = width;
    g_h = height;

    g_window = SDL_CreateWindow("PRIME", width * g_zoom, height * g_zoom, 0);
    if (!g_window) {
        prime_platform_log("SDL_CreateWindow: %s", SDL_GetError());
        return NULL;
    }
    g_renderer = SDL_CreateRenderer(g_window, NULL);
    if (!g_renderer) {
        prime_platform_log("SDL_CreateRenderer: %s", SDL_GetError());
        return NULL;
    }
    SDL_SetRenderLogicalPresentation(g_renderer, width, height,
                                     SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);
    g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_XRGB8888,
                                  SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!g_texture) {
        prime_platform_log("SDL_CreateTexture: %s", SDL_GetError());
        return NULL;
    }
    SDL_SetTextureScaleMode(g_texture, SDL_SCALEMODE_NEAREST);

    size_t size = (size_t)width * (size_t)height * 4u;
    g_fb = calloc(1, size);
    if (!g_fb)
        return NULL;

    lv_display_t *disp = lv_display_create(width, height);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_flush_cb(disp, flush_cb);
    lv_display_set_buffers(disp, g_fb, NULL, (uint32_t)size, LV_DISPLAY_RENDER_MODE_DIRECT);
    return disp;
}

int prime_platform_display_modes(const prime_display_mode_t **modes, int *current)
{
    *modes = NULL;
    *current = -1;
    return 0;
}

bool prime_platform_display_switch(int index)
{
    (void)index;
    return false;
}

static void pointer_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point.x = g_mouse_x;
    data->point.y = g_mouse_y;
    data->state = g_mouse_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void prime_platform_pointer_create(lv_obj_t *cursor)
{
    (void)cursor; /* the OS draws the mouse cursor */
    lv_indev_t *i = lv_indev_create();
    lv_indev_set_type(i, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(i, pointer_read);
}

/* ---------------------------------------------------------- entry point --- */

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--size WxH] [--zoom N] [--data DIR] [ARGS...]\n"
            "  --size WxH   screen resolution (default 1024x768)\n"
            "  --zoom N     integer window zoom (default 1)\n"
            "  --data DIR   data root (default: directory of the executable)\n",
            argv0);
}

int main(int argc, char **argv)
{
    const char *data = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            int w = 0, h = 0;
            if (sscanf(argv[++i], "%dx%d", &w, &h) == 2) {
                g_req_w = w;
                g_req_h = h;
            }
        } else if (!strcmp(argv[i], "--zoom") && i + 1 < argc) {
            g_zoom = atoi(argv[++i]);
            if (g_zoom < 1 || g_zoom > 8)
                g_zoom = 1;
        } else if (!strcmp(argv[i], "--data") && i + 1 < argc) {
            data = argv[++i];
        } else if (argv[i][0] != '-' && g_arg_count < MAX_ARGS) {
            g_args[g_arg_count++] = argv[i];
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    if (data) {
        size_t n = strlen(data);
        snprintf(g_data_dir, sizeof(g_data_dir), "%s%s", data,
                 n && (data[n - 1] == '/' || data[n - 1] == '\\') ? "" : "/");
    } else {
        const char *base = SDL_GetBasePath();
        snprintf(g_data_dir, sizeof(g_data_dir), "%s", base ? base : "./");
    }
    prime_platform_log("PRIME %s (SDL %d.%d.%d), data dir: %s", PRIME_VERSION_STRING,
                       SDL_VERSIONNUM_MAJOR(SDL_GetVersion()),
                       SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
                       SDL_VERSIONNUM_MICRO(SDL_GetVersion()), g_data_dir);

    lv_init();
    prime_platform_lv_setup();

    int rc = prime_app_main();

    lv_deinit();
    if (g_texture)
        SDL_DestroyTexture(g_texture);
    if (g_renderer)
        SDL_DestroyRenderer(g_renderer);
    if (g_window)
        SDL_DestroyWindow(g_window);
    free(g_fb);
    SDL_Quit();
    return rc;
}
