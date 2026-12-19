/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Engines and the host callbacks: data files are mapped read-only, so
 * every process that loads PrimeTsf.dll shares one copy of a dictionary
 * in the system file cache (plan.md §7.4).
 */
#include "tsf.h"

#include <stdarg.h>
#include <stdio.h>

extern "C" {
#include "win32_utf16.h"
#include "win32_setup.h"
}

namespace prime_tsf {

static SRWLOCK g_lock = SRWLOCK_INIT;
static Engine *g_engines[8];
static wchar_t g_data_dir[MAX_PATH];

void CoreLock() { AcquireSRWLockExclusive(&g_lock); }
void CoreUnlock() { ReleaseSRWLockExclusive(&g_lock); }

void Log(const char *fmt, ...)
{
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "PRIME[%lu]: ", GetCurrentProcessId());
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf + n, sizeof(buf) - n - 1, fmt, ap);
    va_end(ap);
    size_t len = strlen(buf);
    if (len + 2 > sizeof(buf))
        len = sizeof(buf) - 2;
    buf[len++] = '\n';
    buf[len] = '\0';
    OutputDebugStringA(buf);

    /* PRIME_TSF_LOG=<file>: also append the messages there. */
    wchar_t path[MAX_PATH];
    DWORD n2 = GetEnvironmentVariableW(L"PRIME_TSF_LOG", path, MAX_PATH);
    if (n2 == 0 || n2 >= MAX_PATH)
        return;
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    DWORD written;
    WriteFile(f, buf, (DWORD)len, &written, nullptr);
    CloseHandle(f);
}

WBuf::~WBuf()
{
    if (data)
        HeapFree(GetProcessHeap(), 0, data);
}

bool WBuf::assign_utf8(const char *s, size_t n)
{
    size_t need = prime_utf8_to_utf16(s, n, nullptr, 0);
    wchar_t *p = (wchar_t *)HeapAlloc(GetProcessHeap(), 0, (need + 1) * sizeof(wchar_t));
    if (!p)
        return false;
    prime_utf8_to_utf16(s, n, (uint16_t *)p, need);
    p[need] = 0;
    if (data)
        HeapFree(GetProcessHeap(), 0, data);
    data = p;
    len = need;
    return true;
}

/* ------------------------------------------------------------------ host */

/* Data root: the DLL's directory, or its parent for the x86 DLL that is
 * installed in a subdirectory. */
static bool FindDataDir()
{
    if (g_data_dir[0])
        return true;
    wchar_t dir[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_module, dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return false;
    for (int tries = 0; tries < 2; tries++) {
        wchar_t *slash = wcsrchr(dir, L'\\');
        if (!slash)
            return false;
        *slash = 0;
        wchar_t ini[MAX_PATH];
        if (_snwprintf_s(ini, MAX_PATH, _TRUNCATE, L"%s\\prime.ini", dir) > 0 &&
            GetFileAttributesW(ini) != INVALID_FILE_ATTRIBUTES) {
            wcscpy_s(g_data_dir, dir);
            return true;
        }
    }
    return false;
}

static void *HostAlloc(void *, size_t size)
{
    return HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
}

static void HostFree(void *, void *ptr)
{
    if (ptr)
        HeapFree(GetProcessHeap(), 0, ptr);
}

/* What a zero-length file maps to (MapViewOfFile cannot map it). */
static const uint32_t g_empty_file = 0;

static prime_status_t HostReadFile(void *, const char *path, void **data, size_t *size)
{
    *data = nullptr;
    *size = 0;
    if (!FindDataDir())
        return PRIME_E_NOT_FOUND;
    wchar_t rel[MAX_PATH];
    size_t n = prime_utf8_to_utf16(path, strlen(path), (uint16_t *)rel, MAX_PATH - 1);
    if (n >= MAX_PATH - 1)
        return PRIME_E_INVALID;
    rel[n] = 0;
    for (size_t i = 0; i < n; i++)
        if (rel[i] == L'/')
            rel[i] = L'\\';
    wchar_t full[MAX_PATH * 2];
    _snwprintf_s(full, MAX_PATH * 2, _TRUNCATE, L"%s\\%s", g_data_dir, rel);

    HANDLE file = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND
                   ? PRIME_E_NOT_FOUND
                   : PRIME_E_IO;
    LARGE_INTEGER li;
    if (!GetFileSizeEx(file, &li) || li.QuadPart > 0xffffffffLL) {
        CloseHandle(file);
        return PRIME_E_IO;
    }
    if (li.QuadPart == 0) {
        CloseHandle(file);
        *data = (void *)&g_empty_file;
        return PRIME_OK;
    }
    /* The view keeps the section and the file open. */
    HANDLE section = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (!section)
        return PRIME_E_IO;
    void *view = MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(section);
    if (!view)
        return PRIME_E_NOMEM;
    *data = view; /* 64 KB aligned */
    *size = (size_t)li.QuadPart;
    return PRIME_OK;
}

static void HostFreeFile(void *, void *data)
{
    if (data && data != &g_empty_file)
        UnmapViewOfFile(data);
}

static void HostLog(void *, const char *message)
{
    Log("%s", message);
}

/* ---------------------------------------------------------------- config */

struct Config {
    bool enabled;
    bool learning;
    bool ascii_punct;
    bool shift_toggle;
    int vertical; /* -1: by language */
    char layout[32];
};

static void CopySpan(char *dst, size_t cap, prime_span_t s)
{
    size_t n = s.len < cap - 1 ? s.len : cap - 1;
    memcpy(dst, s.ptr, n);
    dst[n] = 0;
}

static bool SpanBool(prime_span_t s, bool *out)
{
    if (prime_span_eq(s, "true") || prime_span_eq(s, "yes") || prime_span_eq(s, "on") ||
        prime_span_eq(s, "1"))
        *out = true;
    else if (prime_span_eq(s, "false") || prime_span_eq(s, "no") || prime_span_eq(s, "off") ||
             prime_span_eq(s, "0"))
        *out = false;
    else
        return false;
    return true;
}

static bool ConfigCb(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                     unsigned)
{
    Config *c = (Config *)user;
    if (prime_span_eq(section, "keyboard") && prime_span_eq(key, "layout")) {
        CopySpan(c->layout, sizeof(c->layout), value);
    } else if (prime_span_eq(section, "ime") && prime_span_eq(key, "ascii_punct")) {
        SpanBool(value, &c->ascii_punct);
    } else if (prime_span_eq(section, "windows")) {
        bool b;
        if (prime_span_eq(key, "enabled") && SpanBool(value, &b))
            c->enabled = b;
        else if (prime_span_eq(key, "learning") && SpanBool(value, &b))
            c->learning = b;
        else if (prime_span_eq(key, "shift_toggle") && SpanBool(value, &b))
            c->shift_toggle = b;
        else if (prime_span_eq(key, "candidate_layout"))
            c->vertical = prime_span_eq(value, "vertical") ? 1 : prime_span_eq(value, "horizontal") ? 0 : -1;
    }
    return true;
}

static bool ValidLayoutName(const char *s)
{
    if (!*s)
        return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') ||
              *s == '_' || *s == '-'))
            return false;
    return true;
}

/* Called under CoreGuard, including from registration. Neither registration
 * nor fallback needs to create engines or map dictionaries. */
static unsigned LoadConfig(Config *cfg, prime_methods_t profiles[PRIME_PROFILE_COUNT])
{
    prime_methods_t installed;
    void *ini;
    size_t len;
    prime_status_t status = HostReadFile(nullptr, PRIME_SETUP_STATE, &ini, &len);
    if (status == PRIME_OK) {
        bool valid = prime_methods_read(&installed, (const char *)ini, len);
        HostFreeFile(nullptr, ini);
        if (!valid)
            return 0;
    } else if (status != PRIME_E_NOT_FOUND) {
        return 0;
    }
    if (HostReadFile(nullptr, "prime.ini", &ini, &len) != PRIME_OK) {
        Log("cannot read prime.ini");
        return 0;
    }
    if (cfg) {
        cfg->enabled = true;
        cfg->shift_toggle = true;
        cfg->vertical = -1;
        strcpy_s(cfg->layout, "ansi");
        prime_ini_parse((const char *)ini, len, ConfigCb, cfg, nullptr);
    }
    unsigned mask = prime_methods_profiles((const char *)ini, len,
                                           status == PRIME_OK ? &installed : nullptr, profiles);
    HostFreeFile(nullptr, ini);
    return mask;
}

unsigned InstalledProfilesLocked()
{
    prime_methods_t profiles[PRIME_PROFILE_COUNT];
    return LoadConfig(nullptr, profiles);
}

static Engine *CreateEngine(int profile)
{
    Config cfg = {};
    prime_methods_t profiles[PRIME_PROFILE_COUNT];
    if (!(LoadConfig(&cfg, profiles) & (1u << profile)))
        return nullptr;
    const prime_methods_t &methods = profiles[profile];
    Engine *e = (Engine *)HostAlloc(nullptr, sizeof(Engine));
    if (!e)
        return nullptr;
    memset(e, 0, sizeof(*e));
    e->shift_toggle = cfg.shift_toggle;
    e->vertical = cfg.vertical < 0 ? kProfiles[profile].lang ==
                                         MAKELANGID(LANG_JAPANESE, SUBLANG_JAPANESE_JAPAN)
                                   : cfg.vertical != 0;

    prime_host_t host = { nullptr, HostAlloc, HostFree, HostReadFile, HostFreeFile, HostLog,
                          nullptr };
    if (prime_engine_create(&host, &e->engine) != PRIME_OK) {
        HostFree(nullptr, e);
        return nullptr;
    }
    /* Static dictionaries stay read-only. User files have a separate root
     * and are merged outside the core lock by the Windows front end. */
    char opts[128];
    int n = snprintf(opts, sizeof(opts), "[ime]\nenabled = %s\nascii_punct = %s\n"
                                         "verify_checksum = false\n",
                     cfg.enabled ? "true" : "false", cfg.ascii_punct ? "true" : "false");
    prime_engine_load_config(e->engine, opts, (size_t)n);
    e->learning = cfg.learning && InitUserStore(e) &&
                  prime_engine_enable_shared_user(e->engine) == PRIME_OK;

    for (int i = 0; i < methods.count; i++) {
        const char *id = methods.id[i];
        if (prime_engine_load_method(e->engine, id) != PRIME_OK)
            Log("%s: method %s not available", prime_profile_keys[profile], id);
    }
    if (!prime_engine_method_count(e->engine)) {
        prime_engine_destroy(e->engine);
        HostFree(nullptr, e);
        return nullptr;
    }

    prime_keymap_load_default(&e->keymap, "windows");
    if (ValidLayoutName(cfg.layout)) {
        char path[64];
        snprintf(path, sizeof(path), "layouts/%s.ini", cfg.layout);
        void *text;
        size_t len;
        if (HostReadFile(nullptr, path, &text, &len) == PRIME_OK) {
            if (prime_keymap_load_ini(&e->keymap, (const char *)text, len, "windows") != PRIME_OK)
                Log("%s: %u malformed binding(s), first on line %u", path, e->keymap.errors,
                    e->keymap.first_error_line);
            HostFreeFile(nullptr, text);
        }
    }
    Log("%s: %u method(s)", prime_profile_keys[profile],
        (unsigned)prime_engine_method_count(e->engine));
    return e;
}

Engine *GetEngineLocked(int profile)
{
    if (profile < 0 || profile >= kProfileCount)
        return nullptr;
    if (!g_engines[profile])
        g_engines[profile] = CreateEngine(profile);
    return g_engines[profile];
}

void ShutdownEngines()
{
    CoreGuard g;
    for (Engine *&e : g_engines) {
        if (!e)
            continue;
        if (prime_engine_destroy(e->engine) == PRIME_OK)
            HostFree(nullptr, e);
        e = nullptr;
    }
}

} // namespace prime_tsf
