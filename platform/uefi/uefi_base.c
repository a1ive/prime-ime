/* SPDX-License-Identifier: MPL-2.0 */
/* UEFI time and file services, see uefi_base.h. */
#include "uefi_base.h"

#include <stdlib.h>
#include <string.h>

#ifdef PRIME_COMPRESS_ASSETS
#include "prime_unpack.h"
#endif
#include "prime_ime.h"
#include "prime_utf8.h"

static EFI_HANDLE g_image;
static EFI_BOOT_SERVICES *g_bs;

static EFI_GUID guid_loaded_image = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID guid_simple_fs = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID guid_file_info = EFI_FILE_INFO_ID;
static EFI_GUID guid_timestamp = EFI_TIMESTAMP_PROTOCOL_GUID;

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

static uint32_t counter_ms(uint64_t d)
{
    return (uint32_t)((d / g_tick_freq) * 1000u + (d % g_tick_freq) * 1000u / g_tick_freq);
}

uint32_t prime_uefi_ticks_ms(void)
{
    return counter_ms(read_counter() - g_tick_base);
}

/* ---------------------------------------------------------------- files --- */

static size_t str16len(const CHAR16 *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

static EFI_FILE_PROTOCOL *g_root;
static CHAR16 g_data_dir[256]; /* "\EFI\PRIME" (no trailing backslash) */

bool prime_uefi_image_path(EFI_HANDLE image, CHAR16 *out, size_t chars)
{
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    size_t n = 0;

    if (!chars || g_bs->HandleProtocol(image, &guid_loaded_image, (VOID **)&li) != EFI_SUCCESS ||
        !li)
        return false;
    /* Concatenate the file-path nodes of the image path. */
    EFI_DEVICE_PATH_PROTOCOL *dp = li->FilePath;
    while (dp && dp->Type != END_DEVICE_PATH_TYPE) {
        size_t len = (size_t)dp->Length[0] | (size_t)dp->Length[1] << 8;
        if (len < sizeof(*dp))
            break;
        if (dp->Type == MEDIA_DEVICE_PATH && dp->SubType == MEDIA_FILEPATH_DP) {
            const CHAR16 *p = ((FILEPATH_DEVICE_PATH *)dp)->PathName;
            size_t count = (len - sizeof(*dp)) / sizeof(CHAR16);
            for (size_t i = 0; i < count && p[i]; i++) {
                if (n > 0 && out[n - 1] == L'\\' && p[i] == L'\\')
                    continue;
                if (n + 1 >= chars)
                    return false;
                out[n++] = p[i];
            }
        }
        dp = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)dp + len);
    }
    out[n] = 0;
    return n > 0;
}

static void files_init(void)
{
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;

    if (g_bs->HandleProtocol(g_image, &guid_loaded_image, (VOID **)&li) != EFI_SUCCESS || !li)
        return;
    size_t n = 0;
    if (prime_uefi_image_path(g_image, g_data_dir, sizeof(g_data_dir) / sizeof(g_data_dir[0])))
        n = str16len(g_data_dir);
    else
        g_data_dir[0] = 0;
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

const CHAR16 *prime_uefi_data_dir(void)
{
    return g_data_dir;
}

bool prime_uefi_has_files(void)
{
    return g_root != NULL;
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

static prime_status_t status_of(EFI_STATUS s)
{
    if (s == EFI_SUCCESS)
        return PRIME_OK;
    if (s == EFI_NOT_FOUND)
        return PRIME_E_NOT_FOUND;
    if (s == EFI_OUT_OF_RESOURCES)
        return PRIME_E_NOMEM;
    return PRIME_E_IO;
}

typedef struct asset_reader {
    EFI_FILE_PROTOCOL *file;
    prime_asset_stats_t *stats;
    uint64_t read_ticks; /* accumulate before rounding sub-ms reads */
} asset_reader_t;

static prime_status_t read_exact(void *user, void *buf, size_t len)
{
    asset_reader_t *r = user;
    while (len) {
        UINTN request = len > (1u << 20) ? (1u << 20) : len;
        UINTN chunk = request;
        uint64_t start = r->stats ? read_counter() : 0;
        EFI_STATUS status = r->file->Read(r->file, &chunk, buf);
        if (status != EFI_SUCCESS || !chunk || chunk > request)
            return PRIME_E_IO;
        if (r->stats) {
            r->read_ticks += read_counter() - start;
            r->stats->reads++;
            r->stats->bytes += (uint32_t)chunk;
        }
        buf = (uint8_t *)buf + chunk;
        len -= chunk;
    }
    return PRIME_OK;
}

static prime_status_t read_whole(const char *path, void **data, size_t *size,
                                 prime_asset_stats_t *stats, bool packed)
{
    *data = NULL;
    *size = 0;
    asset_reader_t r = { NULL, stats };
    uint64_t len;
    prime_status_t st = prime_uefi_open_file(path, &r.file, &len);
    if (st != PRIME_OK)
        return st;
    if (len > 0x40000000u) { /* 1 GiB sanity limit */
        st = PRIME_E_IO;
#ifdef PRIME_COMPRESS_ASSETS
    } else if (packed) {
        uint64_t start = stats ? read_counter() : 0;
        st = prime_unpack(read_exact, &r, (size_t)len, data, size);
        if (stats)
            stats->unpack_ms = counter_ms(read_counter() - start - r.read_ticks);
#endif
    } else {
        char *buf = malloc((size_t)len + 1);
        st = buf ? read_exact(&r, buf, (size_t)len) : PRIME_E_NOMEM;
        if (st == PRIME_OK) {
            buf[len] = '\0';
            *data = buf;
            *size = (size_t)len;
        } else {
            free(buf);
        }
    }
    if (stats)
        stats->read_ms = counter_ms(r.read_ticks);
    r.file->Close(r.file);
    return st;
}

prime_status_t prime_uefi_read_file(const char *path, void **data, size_t *size)
{
    return read_whole(path, data, size, NULL, false);
}

prime_status_t prime_uefi_read_asset(const char *path, void **data, size_t *size,
                                     prime_asset_stats_t *stats)
{
    if (stats)
        memset(stats, 0, sizeof(*stats));
#ifdef PRIME_COMPRESS_ASSETS
    /* Keep configuration, user dictionaries and documents on the raw path.
     * Only a missing sibling permits fallback, never a broken frame. */
    size_t n = strlen(path);
    char name[512];
    if (n <= sizeof(name) - sizeof(".zst") &&
        ((!strncmp(path, "dict/", 5) && n > 10 && !strcmp(path + n - 5, ".dict")) ||
         !strcmp(path, "fonts/unifont.bin") || !strcmp(path, "fonts/unifont_jp.bin"))) {
        memcpy(name, path, n);
        memcpy(name + n, ".zst", sizeof(".zst"));
        prime_status_t st = read_whole(name, data, size, stats, true);
        if (st != PRIME_E_NOT_FOUND)
            return st;
    }
#endif
    return read_whole(path, data, size, stats, false);
}

void prime_uefi_free_file(void *data)
{
    free(data);
}

prime_status_t prime_uefi_open_file(const char *path, EFI_FILE_PROTOCOL **file, uint64_t *size)
{
    CHAR16 name[512];
    EFI_FILE_PROTOCOL *f = NULL;

    *file = NULL;
    *size = 0;
    if (!g_root)
        return PRIME_E_UNSUPPORTED;
    if (!uefi_path(path, name, sizeof(name) / sizeof(name[0])))
        return PRIME_E_INVALID;
    EFI_STATUS opened = g_root->Open(g_root, &f, name, EFI_FILE_MODE_READ, 0);
    if (opened != EFI_SUCCESS)
        return status_of(opened);

    UINT8 info_buf[SIZE_OF_EFI_FILE_INFO + 512];
    UINTN info_size = sizeof(info_buf);
    if (f->GetInfo(f, &guid_file_info, &info_size, info_buf) != EFI_SUCCESS ||
        (((EFI_FILE_INFO *)info_buf)->Attribute & EFI_FILE_DIRECTORY)) {
        f->Close(f);
        return PRIME_E_IO;
    }
    *file = f;
    *size = ((EFI_FILE_INFO *)info_buf)->FileSize;
    return PRIME_OK;
}

prime_status_t prime_uefi_read_at(EFI_FILE_PROTOCOL *file, uint64_t offset, void *buf, size_t len)
{
    if (file->SetPosition(file, offset) != EFI_SUCCESS)
        return PRIME_E_IO;
    size_t done = 0;
    while (done < len) {
        UINTN chunk = len - done > (1u << 20) ? (1u << 20) : (UINTN)(len - done);
        if (file->Read(file, &chunk, (UINT8 *)buf + done) != EFI_SUCCESS || chunk == 0)
            return PRIME_E_IO;
        done += chunk;
    }
    return PRIME_OK;
}

/* Create the directory that contains name (one level). */
static bool make_parent(const CHAR16 *name)
{
    CHAR16 dir[512];
    size_t n = str16len(name);
    if (n >= sizeof(dir) / sizeof(dir[0]))
        return false;
    while (n > 0 && name[n - 1] != L'\\')
        n--;
    if (n <= 1)
        return false;
    memcpy(dir, name, (n - 1) * sizeof(CHAR16));
    dir[n - 1] = 0;
    EFI_FILE_PROTOCOL *d = NULL;
    if (g_root->Open(g_root, &d, dir, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                     EFI_FILE_DIRECTORY) != EFI_SUCCESS)
        return false;
    d->Close(d);
    return true;
}

static EFI_STATUS open_rw(const CHAR16 *name, EFI_FILE_PROTOCOL **f, bool create)
{
    UINT64 mode = EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | (create ? EFI_FILE_MODE_CREATE : 0);
    EFI_STATUS s = g_root->Open(g_root, f, (CHAR16 *)name, mode, 0);
    if (s == EFI_NOT_FOUND && create && make_parent(name))
        s = g_root->Open(g_root, f, (CHAR16 *)name, mode, 0);
    return s;
}

/* Write data into an open file and set its size. Closes f. */
static prime_status_t write_all(EFI_FILE_PROTOCOL *f, const void *data, size_t size)
{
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

/*
 * Write in place and then set the file size: an existing file is never
 * deleted first, so a failed write cannot lose more than the new data.
 */
prime_status_t prime_uefi_write_file(const char *path, const void *data, size_t size)
{
    CHAR16 name[512];
    EFI_FILE_PROTOCOL *f = NULL;

    if (!g_root)
        return PRIME_E_UNSUPPORTED;
    if (!uefi_path(path, name, sizeof(name) / sizeof(name[0])))
        return PRIME_E_INVALID;
    EFI_STATUS s = open_rw(name, &f, true);
    if (s != EFI_SUCCESS)
        return status_of(s);
    return write_all(f, data, size);
}

static void temp_name(const CHAR16 *name, CHAR16 *temp)
{
    size_t n = str16len(name);
    memcpy(temp, name, n * sizeof(CHAR16));
    for (const char *s = PRIME_TEMP_SUFFIX; *s; s++)
        temp[n++] = (CHAR16)*s;
    temp[n] = 0;
}

/* Publish a complete temporary file. Open it before removing the old name. */
static prime_status_t publish(const CHAR16 *name, const CHAR16 *temp)
{
    EFI_FILE_PROTOCOL *f = NULL, *old = NULL;
    EFI_STATUS s = open_rw(temp, &f, false);
    if (s != EFI_SUCCESS)
        return status_of(s);
    s = open_rw(name, &old, false);
    if (s == EFI_SUCCESS) {
        if (old->Delete(old) != EFI_SUCCESS) {
            f->Close(f);
            return PRIME_E_IO;
        }
    } else if (s != EFI_NOT_FOUND) {
        f->Close(f);
        return status_of(s);
    }

    /* A bare name renames in place. */
    const CHAR16 *base = name + str16len(name);
    while (base > name && base[-1] != L'\\')
        base--;
    size_t blen = str16len(base);
    UINT8 info_buf[SIZE_OF_EFI_FILE_INFO + 1024];
    UINTN info_size = sizeof(info_buf);
    prime_status_t st = PRIME_E_IO;
    if (f->GetInfo(f, &guid_file_info, &info_size, info_buf) == EFI_SUCCESS &&
        SIZE_OF_EFI_FILE_INFO + (blen + 1) * sizeof(CHAR16) <= sizeof(info_buf)) {
        EFI_FILE_INFO *info = (EFI_FILE_INFO *)info_buf;
        memcpy(info->FileName, base, (blen + 1) * sizeof(CHAR16));
        info->Size = SIZE_OF_EFI_FILE_INFO + (blen + 1) * sizeof(CHAR16);
        if (f->SetInfo(f, &guid_file_info, (UINTN)info->Size, info) == EFI_SUCCESS &&
            f->Flush(f) == EFI_SUCCESS)
            st = PRIME_OK;
    }
    f->Close(f);
    return st;
}

prime_status_t prime_uefi_restore_file(const char *path)
{
    CHAR16 name[512], temp[520];
    if (!g_root)
        return PRIME_E_UNSUPPORTED;
    if (!uefi_path(path, name, sizeof(name) / sizeof(name[0])))
        return PRIME_E_INVALID;
    temp_name(name, temp);
    prime_status_t st = publish(name, temp);
    if (st != PRIME_E_NOT_FOUND)
        return st;

    /* SetInfo can succeed before Flush fails. A retry flushes the new name. */
    EFI_FILE_PROTOCOL *f = NULL;
    EFI_STATUS s = open_rw(name, &f, false);
    if (s != EFI_SUCCESS)
        return status_of(s);
    s = f->Flush(f);
    f->Close(f);
    return status_of(s);
}

prime_status_t prime_uefi_replace_file(const char *path, const void *data, size_t size)
{
    CHAR16 name[512], temp[520];
    EFI_FILE_PROTOCOL *f = NULL;
    if (!g_root)
        return PRIME_E_UNSUPPORTED;
    if (!uefi_path(path, name, sizeof(name) / sizeof(name[0])))
        return PRIME_E_INVALID;
    temp_name(name, temp);

    /* If a previous publish removed the old name but failed to rename,
     * recover the surviving copy before opening the temporary path. */
    EFI_STATUS s = open_rw(name, &f, false);
    if (s == EFI_SUCCESS) {
        f->Close(f);
    } else if (s == EFI_NOT_FOUND) {
        prime_status_t st = publish(name, temp);
        if (st != PRIME_OK && st != PRIME_E_NOT_FOUND)
            return st;
    } else {
        return status_of(s);
    }

    s = open_rw(temp, &f, true);
    if (s != EFI_SUCCESS)
        return status_of(s);
    prime_status_t st = write_all(f, data, size);
    return st == PRIME_OK ? publish(name, temp) : st;
}

/* -------------------------------------------------------------------------- */

void prime_uefi_base_init(EFI_HANDLE image, EFI_SYSTEM_TABLE *st)
{
    g_image = image;
    g_bs = st->BootServices;
    time_init();
    files_init();
}
