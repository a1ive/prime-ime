/* SPDX-License-Identifier: MPL-2.0 */
/* Firmware glue for the UEFI libc shim: heap, console, process exit. */
#undef NULL
#include <Uefi.h>
#include <Protocol/LoadedImage.h>

#include <prime_libc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static EFI_HANDLE g_image;
static EFI_SYSTEM_TABLE *g_st;
static EFI_BOOT_SERVICES *g_bs;
static void (*g_exit_hook)(int status);
/* Applications allocate EfiLoaderData, boot service drivers
 * EfiBootServicesData: the memory type the firmware loaded the image as. */
static EFI_MEMORY_TYPE g_pool_type = EfiLoaderData;

/* Needed by the MSVC-ABI code generator whenever floating point is used. */
int _fltused = 0;

void prime_libc_init(void *image_handle, void *system_table)
{
    g_image = image_handle;
    g_st = system_table;
    g_bs = g_st->BootServices;

    EFI_GUID guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    if (g_bs->HandleProtocol(g_image, &guid, (VOID **)&li) == EFI_SUCCESS && li)
        g_pool_type = li->ImageDataType;
}

void prime_libc_set_exit_hook(void (*hook)(int status))
{
    g_exit_hook = hook;
}

/* ---------------------------------------------------------------- heap --- */

/*
 * AllocatePool only guarantees 8-byte alignment. Each block carries a
 * 16-byte header so the payload is 16-byte aligned (SSE/NEON friendly):
 *   [raw ... pad][size_t size][size_t offset-to-raw] payload
 */
#define HDR 16u

void *malloc(size_t size)
{
    void *raw = NULL;

    if (size > SIZE_MAX - 2 * HDR)
        return NULL;
    if (g_bs->AllocatePool(g_pool_type, size + 2 * HDR, &raw) != EFI_SUCCESS || !raw)
        return NULL;
    uintptr_t p = ((uintptr_t)raw + 2 * HDR - 1) & ~(uintptr_t)(HDR - 1);
    ((size_t *)p)[-2] = size;
    ((size_t *)p)[-1] = p - (uintptr_t)raw;
    return (void *)p;
}

void free(void *ptr)
{
    if (!ptr)
        return;
    uintptr_t p = (uintptr_t)ptr;
    g_bs->FreePool((void *)(p - ((size_t *)p)[-1]));
}

void *calloc(size_t n, size_t size)
{
    if (size && n > SIZE_MAX / size)
        return NULL;
    void *p = malloc(n * size);
    if (p)
        memset(p, 0, n * size);
    return p;
}

void *realloc(void *ptr, size_t size)
{
    if (!ptr)
        return malloc(size);
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    size_t old = ((size_t *)ptr)[-2];
    if (size <= old)
        return ptr;
    void *n = malloc(size);
    if (n) {
        memcpy(n, ptr, old);
        free(ptr);
    }
    return n;
}

void *prime_libc_alloc_pages(size_t size)
{
    EFI_PHYSICAL_ADDRESS addr = 0;
    UINTN pages = EFI_SIZE_TO_PAGES(size);

    if (g_bs->AllocatePages(AllocateAnyPages, g_pool_type, pages, &addr) != EFI_SUCCESS)
        return NULL;
    return (void *)(uintptr_t)addr;
}

void prime_libc_free_pages(void *ptr, size_t size)
{
    if (ptr)
        g_bs->FreePages((EFI_PHYSICAL_ADDRESS)(uintptr_t)ptr, EFI_SIZE_TO_PAGES(size));
}

/* ------------------------------------------------------------- console --- */

struct prime_libc_file { int fd; };
static struct prime_libc_file f_stdout = { 1 }, f_stderr = { 2 };
FILE *const stdout = &f_stdout;
FILE *const stderr = &f_stderr;

void prime_libc_console_write(const char *s, size_t len)
{
    CHAR16 buf[130];
    size_t n = 0;

    if (!g_st || !g_st->ConOut)
        return;
    for (size_t i = 0; i < len;) {
        uint32_t cp = (unsigned char)s[i];
        size_t extra = cp < 0x80 ? 0 : cp < 0xe0 ? 1 : cp < 0xf0 ? 2 : 3;

        if (cp >= 0x80) {
            cp &= 0x3f >> extra;
            for (size_t k = 1; k <= extra && i + k < len; k++)
                cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3f);
        }
        i += extra + 1;
        if (cp == '\n')
            buf[n++] = L'\r';
        /* ConOut is UCS-2: replace supplementary-plane characters. */
        buf[n++] = cp > 0xffff ? 0xfffd : (CHAR16)cp;
        if (n >= 126) {
            buf[n] = 0;
            g_st->ConOut->OutputString(g_st->ConOut, buf);
            n = 0;
        }
    }
    if (n) {
        buf[n] = 0;
        g_st->ConOut->OutputString(g_st->ConOut, buf);
    }
}

int vfprintf(FILE *restrict f, const char *restrict fmt, va_list ap)
{
    char buf[512];
    va_list ap2;

    (void)f;
    va_copy(ap2, ap);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n < 0) {
        va_end(ap2);
        return n;
    }
    if ((size_t)n < sizeof(buf)) {
        prime_libc_console_write(buf, (size_t)n);
    } else {
        char *big = malloc((size_t)n + 1);
        if (big) {
            vsnprintf(big, (size_t)n + 1, fmt, ap2);
            prime_libc_console_write(big, (size_t)n);
            free(big);
        }
    }
    va_end(ap2);
    return n;
}

int fprintf(FILE *restrict f, const char *restrict fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}

int vprintf(const char *restrict fmt, va_list ap)
{
    return vfprintf(stdout, fmt, ap);
}

int printf(const char *restrict fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

int fputs(const char *restrict s, FILE *restrict f)
{
    (void)f;
    prime_libc_console_write(s, strlen(s));
    return 0;
}

int puts(const char *s)
{
    prime_libc_console_write(s, strlen(s));
    prime_libc_console_write("\n", 1);
    return 0;
}

int fputc(int c, FILE *f)
{
    char ch = (char)c;
    (void)f;
    prime_libc_console_write(&ch, 1);
    return (unsigned char)c;
}

int putchar(int c)
{
    return fputc(c, stdout);
}

/* ---------------------------------------------------------------- exit --- */

void exit(int status)
{
    if (g_exit_hook)
        g_exit_hook(status);
    g_bs->Exit(g_image, status == 0 ? EFI_SUCCESS : EFI_ABORTED, 0, NULL);
    for (;;)
        ;
}

void abort(void)
{
    fputs("PRIME: abort()\n", stderr);
    exit(EXIT_FAILURE);
}

void prime_libc_assert_fail(const char *expr, const char *file, int line)
{
    fprintf(stderr, "PRIME: assertion failed: %s (%s:%d)\n", expr, file, line);
    abort();
}
