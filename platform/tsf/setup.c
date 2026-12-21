/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PrimeSetup.exe: install, update or remove PrimeTsf.dll (plan.md §7.4).
 * Plain Win32, so that it runs where PowerShell is old or missing
 * (Windows 7, WinPE, embedded editions).
 *
 * The package is the directory of the program (or its parent, for the
 * copies in x86\ and arm64\): the x64 stage with the x86 and ARM64 stages
 * in x86\ and arm64\ (scripts/tsf.ps1 package). The install directory has
 * the same layout; the DLL of the native architecture is registered with
 * the native regsvr32, the x86 one with the 32-bit regsvr32 for 32-bit
 * programs (win32_setup.h).
 *
 * Unchanged files are skipped. A file that running programs use (the DLL
 * is loaded, dictionaries are mapped) cannot be overwritten or deleted: it
 * is renamed to *.old and Windows deletes it at the next restart. The
 * install records its files in .prime-tsf-files; only those are replaced
 * or removed later.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>

#include "setup_gui.h"

#define PATH_CAP 1024
#define REL_CAP 128
#define MAX_ENTRIES 1024

/* kClsid in platform/tsf/dll.cpp. */
static const wchar_t kServerKey[] =
    L"CLSID\\{D7582517-4891-442E-80CA-28DF84AE9F3B}\\InprocServer32";

typedef struct {
    char rel[MAX_ENTRIES][REL_CAP];
    int count;
} PathSet;

static wchar_t g_package[PATH_CAP];
static wchar_t g_target[PATH_CAP];
static wchar_t g_manifest[PATH_CAP];
static wchar_t g_regsvr[PATH_CAP];     /* native regsvr32 */
static wchar_t g_regsvr_wow[PATH_CAP]; /* 32-bit regsvr32 of 64-bit Windows, or "" */
static prime_setup_arch_t g_arch;
static PathSet g_owned;   /* files the install directory has from us */
static PathSet g_data;    /* data files of the package */
static PathSet g_install; /* what this install puts in place */
static int g_in_use;
static unsigned g_renames;
/* PRIME_SETUP_TEST set: no administrator check, regsvr32 is only printed
 * (tests of the file handling in a scratch directory). */
static bool g_test;
static bool g_gui;
static SetupView g_view;

/* ------------------------------------------------------------- output */

static void Write(HANDLE h, const wchar_t *text)
{
    DWORD n = (DWORD)wcslen(text), written, mode;
    if (GetConsoleMode(h, &mode)) {
        WriteConsoleW(h, text, n, &written, NULL);
        return;
    }
    char buf[8192];
    int len = WideCharToMultiByte(CP_UTF8, 0, text, (int)n, buf, sizeof(buf), NULL, NULL);
    if (len > 0)
        WriteFile(h, buf, (DWORD)len, &written, NULL);
}

static void VPrint(HANDLE h, wchar_t *message, const wchar_t *prefix, const wchar_t *fmt,
                   va_list ap)
{
    wchar_t buf[2048];
    size_t n = 0;
    if (prefix) {
        wcscpy_s(buf, 2048, prefix);
        n = wcslen(buf);
    }
    _vsnwprintf_s(buf + n, 2048 - n, _TRUNCATE, fmt, ap);
    if (g_gui) {
        if (message)
            wcscpy_s(message, ARRAYSIZE(buf), buf);
        return;
    }
    n = wcslen(buf);
    if (n + 3 < 2048) {
        buf[n++] = L'\r';
        buf[n++] = L'\n';
        buf[n] = 0;
    }
    Write(h, buf);
}

static void Print(const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    VPrint(GetStdHandle(STD_OUTPUT_HANDLE), NULL, NULL, fmt, ap);
    va_end(ap);
}

static void Warn(const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    VPrint(GetStdHandle(STD_ERROR_HANDLE), g_view.warning, L"Warning: ", fmt, ap);
    va_end(ap);
}

static bool Fail(const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    VPrint(GetStdHandle(STD_ERROR_HANDLE), g_view.error, L"Error: ", fmt, ap);
    va_end(ap);
    return false;
}

/* The system's text for a Win32 error code. */
static const wchar_t *ErrorText(DWORD code)
{
    static wchar_t buf[512];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                             code, 0, buf, 512, NULL);
    while (n && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n' || buf[n - 1] == L' '))
        buf[--n] = 0;
    if (!n)
        _snwprintf_s(buf, 512, _TRUNCATE, L"error %lu", code);
    return buf;
}

/* -------------------------------------------------------------- paths */

static bool Join(wchar_t *out, const wchar_t *dir, const char *rel)
{
    size_t n = wcslen(dir);
    size_t m = strlen(rel);
    if (n + 1 + m + 1 > PATH_CAP)
        return false;
    wcscpy_s(out, PATH_CAP, dir);
    out[n++] = L'\\';
    for (size_t i = 0; i < m; i++)
        out[n + i] = (wchar_t)(unsigned char)rel[i];
    out[n + m] = 0;
    return true;
}

static bool Exists(const wchar_t *path, bool *is_dir)
{
    DWORD a = GetFileAttributesW(path);
    if (a == INVALID_FILE_ATTRIBUTES)
        return false;
    if (is_dir)
        *is_dir = (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    return true;
}

static bool IsFile(const wchar_t *path)
{
    bool dir;
    return Exists(path, &dir) && !dir;
}

/* Only ordinary files and directories: no junctions or symbolic links. */
static bool CheckOrdinary(const wchar_t *path)
{
    DWORD a = GetFileAttributesW(path);
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT))
        return Fail(L"PRIME cannot use a junction or symbolic link: %s", path);
    return true;
}

/* Target path of a package path; its directory and itself are checked. */
static bool TargetPath(const char *rel, wchar_t *out)
{
    if (!Join(out, g_target, rel))
        return Fail(L"path too long: %s", g_target);
    wchar_t *slash = wcsrchr(out, L'\\');
    *slash = 0;
    bool ok = CheckOrdinary(out);
    *slash = L'\\';
    return ok && CheckOrdinary(out);
}

/* ----------------------------------------------------------- path sets */

static int Find(const PathSet *s, const char *rel)
{
    for (int i = 0; i < s->count; i++)
        if (lstrcmpiA(s->rel[i], rel) == 0)
            return i;
    return -1;
}

static bool Add(PathSet *s, const char *rel)
{
    if (Find(s, rel) >= 0)
        return true;
    if (s->count == MAX_ENTRIES || strlen(rel) >= REL_CAP)
        return Fail(L"too many files");
    strcpy_s(s->rel[s->count++], REL_CAP, rel);
    return true;
}

static void RemoveAt(PathSet *s, int i)
{
    if (i != s->count - 1)
        strcpy_s(s->rel[i], REL_CAP, s->rel[s->count - 1]);
    s->count--;
}

/* -------------------------------------------------------------- files */

static bool ReadAll(const wchar_t *path, char **data, size_t *len)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return Fail(L"cannot read %s: %s", path, ErrorText(GetLastError()));
    LARGE_INTEGER size;
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart < (1 << 20);
    char *buf = ok ? (char *)HeapAlloc(GetProcessHeap(), 0, (size_t)size.QuadPart + 1) : NULL;
    DWORD got = 0;
    ok = buf && ReadFile(f, buf, (DWORD)size.QuadPart, &got, NULL) && got == size.QuadPart;
    CloseHandle(f);
    if (!ok) {
        if (buf)
            HeapFree(GetProcessHeap(), 0, buf);
        return Fail(L"cannot read %s", path);
    }
    *data = buf;
    *len = got;
    return true;
}

static bool SameContent(const wchar_t *a, const wchar_t *b)
{
    static char ba[65536], bb[65536];
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE fa = CreateFileW(a, GENERIC_READ, share, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
                            NULL);
    if (fa == INVALID_HANDLE_VALUE)
        return false;
    HANDLE fb = CreateFileW(b, GENERIC_READ, share, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
                            NULL);
    if (fb == INVALID_HANDLE_VALUE) {
        CloseHandle(fa);
        return false;
    }
    LARGE_INTEGER sa, sb;
    bool same = GetFileSizeEx(fa, &sa) && GetFileSizeEx(fb, &sb) && sa.QuadPart == sb.QuadPart;
    while (same) {
        DWORD na = 0, nb = 0;
        if (!ReadFile(fa, ba, sizeof(ba), &na, NULL) || !ReadFile(fb, bb, sizeof(bb), &nb, NULL) ||
            na != nb || memcmp(ba, bb, na) != 0) {
            same = false;
            break;
        }
        if (na == 0)
            break;
    }
    CloseHandle(fa);
    CloseHandle(fb);
    return same;
}

/*
 * Running programs keep the DLL loaded and the dictionaries mapped: such a
 * file cannot be overwritten or deleted, only renamed. Rename it first, so
 * that the name is free at once, then delete it, or have Windows delete it
 * at the next restart.
 */
static bool RemoveOrRename(const wchar_t *path)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t old[PATH_CAP];
    _snwprintf_s(old, PATH_CAP, _TRUNCATE, L"%s.%04u%02u%02u%02u%02u%02u-%lu-%u.old", path,
                 t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, GetCurrentProcessId(),
                 g_renames++);
    if (MoveFileExW(path, old, 0)) {
        if (DeleteFileW(old))
            return true;
        if (MoveFileExW(old, NULL, MOVEFILE_DELAY_UNTIL_REBOOT))
            g_in_use++;
        else
            Warn(L"could not schedule the deletion of %s", old);
        return true;
    }
    DWORD err = GetLastError();
    if (DeleteFileW(path))
        return true;
    return Fail(L"cannot remove %s: %s", path, ErrorText(err));
}

/* Create dir and the directories above it that are missing. */
static bool CreateDirectories(const wchar_t *dir, int depth)
{
    if (CreateDirectoryW(dir, NULL))
        return true;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        bool is_dir;
        return Exists(dir, &is_dir) && is_dir;
    }
    if (GetLastError() != ERROR_PATH_NOT_FOUND || depth > 32)
        return false;
    wchar_t parent[PATH_CAP];
    wcscpy_s(parent, PATH_CAP, dir);
    wchar_t *slash = wcsrchr(parent, L'\\');
    if (!slash || slash == parent)
        return false;
    *slash = 0;
    return CreateDirectories(parent, depth + 1) && CreateDirectoryW(dir, NULL);
}

static bool EnsureDirectory(const wchar_t *dir)
{
    if (!CreateDirectories(dir, 0))
        return Fail(L"cannot create %s: %s", dir, ErrorText(GetLastError()));
    return CheckOrdinary(dir);
}

/* Copy src to dst unless dst is identical already. */
static bool InstallFile(const wchar_t *src, const wchar_t *dst, bool replace)
{
    if (replace && IsFile(dst)) {
        if (SameContent(src, dst))
            return true;
        if (!RemoveOrRename(dst))
            return false;
    } else {
        wchar_t dir[PATH_CAP];
        wcscpy_s(dir, PATH_CAP, dst);
        *wcsrchr(dir, L'\\') = 0;
        if (!EnsureDirectory(dir))
            return false;
    }
    if (!CopyFileW(src, dst, TRUE))
        return Fail(L"cannot copy %s to %s: %s", src, dst, ErrorText(GetLastError()));
    return true;
}

/* Remove the directories of the given files and the target when empty. */
static void RemoveEmptyDirectories(const PathSet *files)
{
    for (int i = 0; i < files->count; i++) {
        wchar_t path[PATH_CAP];
        if (strchr(files->rel[i], '\\') && Join(path, g_target, files->rel[i])) {
            *wcsrchr(path, L'\\') = 0;
            RemoveDirectoryW(path); /* fails unless empty */
        }
    }
    RemoveDirectoryW(g_target);
}

/* ----------------------------------------------------------- manifest */

/* Publish generated files only after writing the complete replacement. */
static bool WriteAtomic(const wchar_t *path, const char *buf, size_t n, bool replace)
{
    wchar_t temp[PATH_CAP];
    if (_snwprintf_s(temp, PATH_CAP, _TRUNCATE, L"%s.%lu-%u.tmp", path,
                     GetCurrentProcessId(), g_renames++) < 0)
        return Fail(L"path too long: %s", path);
    HANDLE f = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return Fail(L"cannot write %s: %s", path, ErrorText(GetLastError()));
    DWORD written;
    DWORD error = WriteFile(f, buf, (DWORD)n, &written, NULL) ? ERROR_SUCCESS : GetLastError();
    CloseHandle(f);
    if (!error && written != n)
        error = ERROR_WRITE_FAULT;
    DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
    if (!error) {
        /* A reader can briefly deny replacement between consecutive writes.
         * Retry the rename only. Never truncate or delete the original. */
        for (unsigned attempt = 0;; attempt++) {
            if (MoveFileExW(temp, path, flags))
                return true;
            error = GetLastError();
            if (attempt == 4 || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED))
                break;
            Sleep(10u << attempt);
        }
    }
    DeleteFileW(temp);
    return Fail(L"cannot write %s: %s", path, ErrorText(error));
}

static bool WriteManifest(void)
{
    static char buf[MAX_ENTRIES * (REL_CAP + 2)];
    size_t n = 0;
    for (int i = 0; i < g_owned.count; i++) {
        size_t m = strlen(g_owned.rel[i]);
        memcpy(buf + n, g_owned.rel[i], m);
        n += m;
        buf[n++] = '\r';
        buf[n++] = '\n';
    }
    return WriteAtomic(g_manifest, buf, n, true);
}

static bool ReadManifest(void)
{
    char *data;
    size_t len, pos = 0, n;
    const char *line;
    if (!ReadAll(g_manifest, &data, &len))
        return false;
    bool ok = true;
    while (ok && prime_setup_next_line(data, len, &pos, &line, &n)) {
        char rel[REL_CAP];
        if (n >= REL_CAP || prime_setup_classify(line, n) == PRIME_SETUP_INVALID) {
            ok = Fail(L"invalid PRIME install manifest entry in %s", g_manifest);
            break;
        }
        memcpy(rel, line, n);
        rel[n] = 0;
        wchar_t path[PATH_CAP];
        ok = TargetPath(rel, path) && Add(&g_owned, rel);
    }
    HeapFree(GetProcessHeap(), 0, data);
    return ok;
}

/* ------------------------------------------------------------ package */

/* The data files of the package (prime.ini, dict\*, ...). */
static bool ScanPackage(const wchar_t *dir, const char *prefix, int depth)
{
    wchar_t pattern[PATH_CAP];
    _snwprintf_s(pattern, PATH_CAP, _TRUNCATE, L"%s\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return true;
    bool ok = true;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        char rel[REL_CAP];
        size_t n = strlen(prefix), m = wcslen(fd.cFileName);
        if (n + m + 1 >= REL_CAP)
            continue;
        memcpy(rel, prefix, n);
        bool ascii = true;
        for (size_t i = 0; i < m; i++) {
            ascii = ascii && fd.cFileName[i] < 0x80;
            rel[n + i] = (char)fd.cFileName[i];
        }
        rel[n + m] = 0;
        if (!ascii || fd.cFileName[0] == L'.')
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth == 0) {
                wchar_t sub[PATH_CAP];
                _snwprintf_s(sub, PATH_CAP, _TRUNCATE, L"%s\\%s", dir, fd.cFileName);
                rel[n + m] = '\\';
                rel[n + m + 1] = 0;
                ok = ScanPackage(sub, rel, 1);
            }
        } else if (prime_setup_classify(rel, n + m) == PRIME_SETUP_DATA) {
            ok = Add(&g_data, rel);
        }
    } while (ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static bool PackageFile(const char *rel, wchar_t *out)
{
    return Join(out, g_package, rel) && IsFile(out);
}

/* The package: the program's directory or its parent, with prime.ini. */
static bool FindPackage(void)
{
    DWORD n = GetModuleFileNameW(NULL, g_package, PATH_CAP);
    if (n == 0 || n >= PATH_CAP)
        return false;
    for (int tries = 0; tries < 2; tries++) {
        wchar_t *slash = wcsrchr(g_package, L'\\');
        if (!slash)
            break;
        *slash = 0;
        wchar_t ini[PATH_CAP];
        if (Join(ini, g_package, "prime.ini") && IsFile(ini))
            return true;
    }
    return false;
}

/* ------------------------------------------------------------- system */

static prime_setup_arch_t NativeArch(bool *wow_process)
{
    BOOL wow = FALSE;
    *wow_process = IsWow64Process(GetCurrentProcess(), &wow) && wow;
    typedef BOOL(WINAPI * IsWow64Process2Fn)(HANDLE, USHORT *, USHORT *);
    /* Windows 10 1511 and later; the only one that sees ARM64 from an
     * emulated process. */
    IsWow64Process2Fn fn = (IsWow64Process2Fn)(void *)GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2");
    USHORT process, native;
    if (fn && fn(GetCurrentProcess(), &process, &native)) {
        if (native == IMAGE_FILE_MACHINE_ARM64)
            return PRIME_SETUP_ARM64;
        if (native == IMAGE_FILE_MACHINE_AMD64)
            return PRIME_SETUP_X64;
        if (native == IMAGE_FILE_MACHINE_I386)
            return PRIME_SETUP_X86;
    }
    if (*wow_process)
        return PRIME_SETUP_X64;
#if defined(_M_ARM64)
    return PRIME_SETUP_ARM64;
#elif defined(_M_X64)
    return PRIME_SETUP_X64;
#else
    return PRIME_SETUP_X86;
#endif
}

static const wchar_t *ArchName(prime_setup_arch_t arch)
{
    return arch == PRIME_SETUP_ARM64 ? L"ARM64" : arch == PRIME_SETUP_X64 ? L"x64" : L"x86";
}

static void FindRegsvr(bool wow_process)
{
    wchar_t dir[PATH_CAP];
    /* A 32-bit process sees SysWOW64 as System32; Sysnative is the real one. */
    if (wow_process) {
        UINT n = GetWindowsDirectoryW(dir, PATH_CAP);
        if (n && n < PATH_CAP)
            _snwprintf_s(g_regsvr, PATH_CAP, _TRUNCATE, L"%s\\Sysnative\\regsvr32.exe", dir);
    } else {
        UINT n = GetSystemDirectoryW(dir, PATH_CAP);
        if (n && n < PATH_CAP)
            _snwprintf_s(g_regsvr, PATH_CAP, _TRUNCATE, L"%s\\regsvr32.exe", dir);
    }
    /* 64-bit WinPE has no WOW64 unless it was added. */
    UINT n = GetSystemWow64DirectoryW(dir, PATH_CAP);
    if (n && n < PATH_CAP) {
        _snwprintf_s(g_regsvr_wow, PATH_CAP, _TRUNCATE, L"%s\\regsvr32.exe", dir);
        if (!IsFile(g_regsvr_wow))
            g_regsvr_wow[0] = 0;
    }
}

static bool IsAdministrator(void)
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    PSID admins;
    BOOL member = FALSE;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0,
                                 0, 0, 0, 0, 0, &admins)) {
        if (!CheckTokenMembership(NULL, admins, &member))
            member = FALSE;
        FreeSid(admins);
    }
    return member != FALSE;
}

/* Whether the COM server of PRIME in that registry view is `path`. */
static bool IsRegistered(const wchar_t *path, bool wow)
{
    if (g_test)
        return false;
    HKEY key;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, kServerKey, 0,
                      KEY_QUERY_VALUE | (wow ? KEY_WOW64_32KEY : KEY_WOW64_64KEY),
                      &key) != ERROR_SUCCESS)
        return false;
    wchar_t value[PATH_CAP];
    DWORD type, size = sizeof(value) - sizeof(wchar_t);
    bool same = false;
    if (RegQueryValueExW(key, NULL, NULL, &type, (BYTE *)value, &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        value[size / sizeof(wchar_t)] = 0;
        same = lstrcmpiW(value, path) == 0;
    }
    RegCloseKey(key);
    return same;
}

/* Run regsvr32 [/u] on dll; returns its exit code (0: success). */
static DWORD Regsvr(const wchar_t *exe, const wchar_t *dll, bool unregister)
{
    wchar_t cmd[PATH_CAP * 2 + 32];
    _snwprintf_s(cmd, PATH_CAP * 2 + 32, _TRUNCATE, L"\"%s\" /s%s \"%s\"", exe,
                 unregister ? L" /u" : L"", dll);
    if (g_test) {
        Print(L"[test] %s", cmd);
        return 0;
    }
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        DWORD err = GetLastError();
        Fail(L"cannot run %s: %s", exe, ErrorText(err));
        return err ? err : 1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

static bool Register(const char *rel, const wchar_t *path)
{
    bool wow = prime_setup_dll_is_wow(g_arch, rel, strlen(rel));
    DWORD code = Regsvr(wow ? g_regsvr_wow : g_regsvr, path, false);
    if (code == 0)
        return true;
    /* regsvr32: 3 LoadLibrary, 4 entry point, 5 DllRegisterServer failed. */
    return Fail(L"regsvr32 %s failed (%lu)%s", path, code,
                code == 3 ? L": the DLL cannot be loaded on this Windows" : L"");
}

static void Unregister(const char *rel, const wchar_t *path)
{
    bool wow = prime_setup_dll_is_wow(g_arch, rel, strlen(rel));
    if (wow && !g_regsvr_wow[0])
        return;
    Regsvr(wow ? g_regsvr_wow : g_regsvr, path, true);
}

/* --------------------------------------------------------------- main */

/* Earlier installs have no manifest: adopt registered DLLs and the files
 * that match the package. */
static bool AdoptLegacy(void)
{
    static const char *const dlls[] = { "PrimeTsf.dll", "x86\\PrimeTsf.dll",
                                        "arm64\\PrimeTsf.dll" };
    PathSet *candidates = &g_install; /* empty until the install starts */
    for (int i = 0; i < g_data.count; i++)
        if (!Add(candidates, g_data.rel[i]))
            return false;
    for (size_t i = 0; i < sizeof(dlls) / sizeof(dlls[0]); i++)
        if (!Add(candidates, dlls[i]))
            return false;
    for (int i = 0; i < candidates->count; i++) {
        const char *rel = candidates->rel[i];
        wchar_t path[PATH_CAP], src[PATH_CAP];
        if (!TargetPath(rel, path))
            return false;
        if (!IsFile(path))
            continue;
        bool adopt = false;
        if (prime_setup_classify(rel, strlen(rel)) == PRIME_SETUP_DLL)
            adopt = IsRegistered(path, prime_setup_dll_is_wow(g_arch, rel, strlen(rel)));
        if (!adopt && PackageFile(rel, src))
            adopt = SameContent(src, path);
        if (adopt && !Add(&g_owned, rel))
            return false;
    }
    candidates->count = 0;
    return true;
}

static bool PlanFile(const char *rel)
{
    wchar_t path[PATH_CAP];
    if (!TargetPath(rel, path))
        return false;
    /* A file in place of a directory makes the leaf look absent. Check
     * the parent before any manifest or installed file is replaced. */
    wchar_t *slash = wcsrchr(path, L'\\');
    *slash = 0;
    if (IsFile(path))
        return Fail(L"install directory is occupied by a file: %s", path);
    *slash = L'\\';
    if (Exists(path, NULL) && (Find(&g_owned, rel) < 0 || !IsFile(path)))
        return Fail(L"install destination is occupied: %s", path);
    return Add(&g_install, rel);
}

/* Keep ownership and selection separate. Only the manifest grants permission
 * to replace or delete a file, including installed.ini itself. */
static bool MethodFile(const char *rel)
{
    return !_strnicmp(rel, "methods\\", 8) || !_strnicmp(rel, "dict\\", 5);
}

static bool Inventory(const PathSet *files, prime_methods_t *methods)
{
    methods->count = 0;
    for (int i = 0; i < files->count; i++) {
        const char *rel = files->rel[i];
        size_t n = strlen(rel);
        if (n > 12 && !_strnicmp(rel, "methods\\", 8) && !_stricmp(rel + n - 4, ".ini") &&
            !prime_methods_add(methods, rel + 8, n - 12))
            return Fail(L"invalid method file or too many methods: %S", rel);
    }
    return true;
}

static bool InstalledMethods(prime_methods_t *methods)
{
    if (Find(&g_owned, PRIME_SETUP_STATE) < 0)
        return Inventory(&g_owned, methods);
    wchar_t path[PATH_CAP];
    char *data;
    size_t len;
    if (!TargetPath(PRIME_SETUP_STATE, path) || !ReadAll(path, &data, &len))
        return false;
    bool ok = prime_methods_read(methods, data, len);
    HeapFree(GetProcessHeap(), 0, data);
    return ok || Fail(L"invalid %s; reinstall with --methods=... to repair", path);
}

static bool ReadMethod(const char *id, bool installed, char rel[REL_CAP],
                       prime_setup_method_t *method)
{
    const PathSet *files = installed ? &g_owned : &g_data;
    sprintf_s(rel, REL_CAP, "methods\\%s.ini", id);
    wchar_t path[PATH_CAP];
    if (Find(files, rel) < 0 || !(installed ? TargetPath(rel, path) : Join(path, g_package, rel)))
        return Fail(L"method unavailable: %S", id);
    char *data;
    size_t len;
    if (!ReadAll(path, &data, &len))
        return false;
    bool ok = prime_setup_parse_method(data, len, id, method);
    HeapFree(GetProcessHeap(), 0, data);
    if (!ok)
        return Fail(L"invalid method configuration: %s", path);
    for (unsigned i = 0; i < method->count; i++) {
        const char *dict = method->path[i];
        if (Find(files, dict) < 0 || !Join(path, installed ? g_target : g_package, dict) ||
            !IsFile(path))
            return Fail(L"missing dictionary for %S: %S", id, dict);
    }
    return true;
}

/* Preview the installed settings when available, otherwise the package. */
static bool ReadLearning(void)
{
    wchar_t path[PATH_CAP];
    if (!TargetPath("prime.ini", path))
        return false;
    if ((Find(&g_owned, "prime.ini") < 0 || !IsFile(path)) && !PackageFile("prime.ini", path))
        return Fail(L"missing prime.ini");
    char *data;
    size_t len;
    if (!ReadAll(path, &data, &len))
        return false;
    size_t after = prime_setup_learning(data, len, &g_view.learning, true, NULL);
    if (g_view.learning)
        after = prime_setup_learning(data, len, &g_view.learning, false, NULL);
    g_view.learning_size_delta = (int)after - (int)len;
    HeapFree(GetProcessHeap(), 0, data);
    return true;
}

/* Read again at apply time to preserve unrelated edits made with the dialog open.
 * Only a manifest-owned file may be replaced, never the source package. */
static bool SetLearning(bool enable)
{
    wchar_t path[PATH_CAP];
    if (Find(&g_owned, "prime.ini") < 0)
        return Fail(L"No installed prime.ini in %s.", g_target);
    char *data;
    size_t len;
    if (!TargetPath("prime.ini", path) || !ReadAll(path, &data, &len))
        return false;
    char *buf = HeapAlloc(GetProcessHeap(), 0, len + PRIME_LEARNING_EXTRA);
    if (!buf) {
        HeapFree(GetProcessHeap(), 0, data);
        return Fail(L"Not enough memory to update prime.ini.");
    }
    bool current;
    size_t n = prime_setup_learning(data, len, &current, enable, buf);
    bool ok = n < (1 << 20) ? (current == enable || WriteAtomic(path, buf, n, true))
                             : Fail(L"Updated prime.ini is too large.");
    HeapFree(GetProcessHeap(), 0, buf);
    HeapFree(GetProcessHeap(), 0, data);
    if (ok)
        Print(L"Learning for all users: %s. Restart apps using PRIME.", enable ? L"on" : L"off");
    return ok;
}

static bool PlanMethods(const prime_methods_t *methods, bool removing)
{
    for (int i = 0; i < methods->count; i++) {
        char rel[REL_CAP];
        prime_setup_method_t method;
        if (!ReadMethod(methods->id[i], removing, rel, &method) || !PlanFile(rel))
            return false;
        for (unsigned j = 0; j < method.count; j++)
            if (!PlanFile(method.path[j]))
                return false;
    }
    /* Preserve the installed keyboard and language settings on upgrade.
     * Check the same profile mapping the DLL will use before changing files. */
    wchar_t ini[PATH_CAP];
    if (!TargetPath("prime.ini", ini))
        return false;
    if (Find(&g_owned, "prime.ini") < 0 || !IsFile(ini)) {
        if (removing || !PackageFile("prime.ini", ini))
            return Fail(L"missing prime.ini");
    }
    char *data;
    size_t len;
    if (!ReadAll(ini, &data, &len))
        return false;
    prime_methods_t profiles[PRIME_PROFILE_COUNT];
    unsigned mask = prime_methods_profiles(data, len, methods, profiles);
    HeapFree(GetProcessHeap(), 0, data);
    if (!mask)
        return Fail(L"no selected method is enabled in [windows] of %s", ini);
    for (int i = 0; i < PRIME_PROFILE_COUNT; i++)
        if (mask & (1u << i))
            Print(L"Profile: %S", prime_profile_keys[i]);
    return PlanFile(PRIME_SETUP_STATE);
}

static bool WriteSelection(const prime_methods_t *methods)
{
    char buf[PRIME_SETUP_STATE_CAP];
    size_t len = prime_methods_write(methods, buf);
    wchar_t path[PATH_CAP];
    bool owned = Find(&g_owned, PRIME_SETUP_STATE) >= 0;
    if (!TargetPath(PRIME_SETUP_STATE, path) || !WriteAtomic(path, buf, len, owned))
        return false;
    if (owned || (Add(&g_owned, PRIME_SETUP_STATE) && WriteManifest()))
        return true;
    DeleteFileW(path);
    return false;
}

static bool InstallTracked(const char *rel)
{
    wchar_t src[PATH_CAP], dst[PATH_CAP];
    if (!PackageFile(rel, src))
        return Fail(L"%S missing from the package", rel);
    if (!TargetPath(rel, dst))
        return false;
    bool owned = Find(&g_owned, rel) >= 0;
    if (!InstallFile(src, dst, owned))
        return false;
    if (owned || (Add(&g_owned, rel) && WriteManifest()))
        return true;
    /* CopyFileW created this path exclusively. Undo the copy if ownership
     * could not be recorded. */
    if (!DeleteFileW(dst))
        Warn(L"could not remove the unrecorded file %s", dst);
    return false;
}

static int Uninstall(void)
{
    for (int i = 0; i < g_owned.count; i++) {
        const char *rel = g_owned.rel[i];
        wchar_t path[PATH_CAP];
        if (prime_setup_classify(rel, strlen(rel)) == PRIME_SETUP_DLL && TargetPath(rel, path) &&
            IsFile(path) && IsRegistered(path, prime_setup_dll_is_wow(g_arch, rel, strlen(rel))))
            Unregister(rel, path);
    }
    bool ok = true;
    for (int i = 0; i < g_owned.count; i++) {
        wchar_t path[PATH_CAP];
        if (TargetPath(g_owned.rel[i], path) && IsFile(path))
            ok = RemoveOrRename(path) && ok;
    }
    if (IsFile(g_manifest) && !DeleteFileW(g_manifest))
        ok = Fail(L"cannot delete %s: %s", g_manifest, ErrorText(GetLastError()));
    if (g_owned.count)
        RemoveEmptyDirectories(&g_owned);
    if (g_in_use)
        Print(L"%d file(s) are still in use by running programs; Windows deletes them at the "
              L"next restart.",
              g_in_use);
    if (!ok)
        return 1;
    Print(g_owned.count ? L"PRIME removed from %s." : L"No PRIME files found in %s.", g_target);
    return 0;
}

/* A preview may be requested repeatedly. Only the scratch plan changes. */
static bool PrepareInstall(const prime_methods_t *methods, bool removing,
                           prime_setup_plan_t *plan, bool *have_wow)
{
    g_install.count = 0;
    prime_setup_plan(g_arch, plan);
    wchar_t src[PATH_CAP], path[PATH_CAP];
    if (!removing && !PackageFile(plan->dll, src))
        return Fail(L"this package has no %S for %s Windows", plan->dll, ArchName(g_arch));
    bool have_setup = PackageFile(plan->setup, src);
    *have_wow = plan->wow_dll && g_regsvr_wow[0] && PackageFile(plan->wow_dll, src);
    /* Partial removal works from the installed files alone. Do not copy
     * anything from the calling package or drop a different architecture. */
    const PathSet *files = removing ? &g_owned : &g_data;
    for (int i = 0; i < files->count; i++) {
        const char *rel = files->rel[i];
        if (!MethodFile(rel) && !PlanFile(rel))
            return false;
    }
    if (!removing && ((have_setup && !PlanFile(plan->setup)) || !PlanFile(plan->dll) ||
                      (*have_wow && !PlanFile(plan->wow_dll))))
        return false;
    if (!methods->count)
        return Fail(L"no methods in the package");
    if (!PlanMethods(methods, removing))
        return false;
    if (removing && (Find(&g_install, plan->dll) < 0 || !TargetPath(plan->dll, path) ||
                     !IsFile(path)))
        return Fail(L"missing installed %S; reinstall to repair", plan->dll);
    return true;
}

static int Install(const prime_methods_t *methods, bool removing, int learning)
{
    prime_setup_plan_t plan;
    wchar_t path[PATH_CAP];
    bool have_wow;
    if (!PrepareInstall(methods, removing, &plan, &have_wow))
        return 1;
    if (!IsFile(g_manifest) && Find(&g_owned, plan.dll) < 0) {
        /* Without evidence of an earlier installation, do not remove
         * matching files outside the requested subset as obsolete. */
        for (int i = g_owned.count - 1; i >= 0; i--)
            if (Find(&g_install, g_owned.rel[i]) < 0)
                RemoveAt(&g_owned, i);
    }
    if (!EnsureDirectory(g_target))
        return 1;
    if (!IsFile(g_manifest) && !WriteManifest())
        return 1;

    if (!removing) {
        for (int i = 0; i < g_install.count; i++) {
            const char *rel = g_install.rel[i];
            if (!_stricmp(rel, PRIME_SETUP_STATE))
                continue;
            if (!_stricmp(rel, "prime.ini") && Find(&g_owned, rel) >= 0 &&
                TargetPath(rel, path) && IsFile(path))
                continue;
            if (!InstallTracked(rel))
                return 1;
        }
    }
    if ((learning >= 0 && !SetLearning(learning != 0)) || !WriteSelection(methods))
        return 1;
    for (int i = 0; i < g_install.count; i++) {
        const char *rel = g_install.rel[i];
        if (prime_setup_classify(rel, strlen(rel)) != PRIME_SETUP_DLL)
            continue;
        if (!TargetPath(rel, path))
            return 1;
        bool wow = prime_setup_dll_is_wow(g_arch, rel, strlen(rel));
        if (removing && !g_test && !IsRegistered(path, wow))
            continue;
        if (!Register(rel, path))
            return 1;
    }
    if (!removing && !have_wow && plan.wow_dll && g_regsvr_wow[0]) {
        const wchar_t *notice = L"The package has no %S: 32-bit programs will not see PRIME.";
        if (g_gui)
            Warn(notice, plan.wow_dll);
        else
            Print(notice, plan.wow_dll);
    }

    /* Files of an earlier install that this one does not use. */
    PathSet *stale = &g_data; /* reused: the data files are installed */
    stale->count = 0;
    for (int i = g_owned.count - 1; i >= 0; i--) {
        const char *rel = g_owned.rel[i];
        if (Find(&g_install, rel) >= 0)
            continue;
        if (TargetPath(rel, path) && IsFile(path)) {
            bool wow = prime_setup_dll_is_wow(g_arch, rel, strlen(rel));
            if (prime_setup_classify(rel, strlen(rel)) == PRIME_SETUP_DLL &&
                IsRegistered(path, wow))
                Unregister(rel, path);
            if (!RemoveOrRename(path))
                return 1;
        }
        if (!Add(stale, rel))
            return 1;
        RemoveAt(&g_owned, i);
    }
    if (!WriteManifest())
        return 1;
    RemoveEmptyDirectories(stale);

    if (g_in_use) {
        Print(L"%d file(s) in use were renamed to *.old: programs started from now on use the new",
              g_in_use);
        Print(L"files; Windows deletes the old ones at the next restart.");
    }
    if (removing) {
        Print(L"PRIME updated in %s. Methods remaining: %d.", g_target, methods->count);
        return 0;
    }
    Print(L"PRIME installed in %s (%s).", g_target, ArchName(g_arch));
    Print(L"If it is not listed, add it in the language settings (keyboards), then switch with "
          L"Win+Space.");
    return 0;
}

/* ----------------------------------------------------- graphical setup */

static bool AddSize(const wchar_t *dir, const char *rel, uint64_t *bytes)
{
    wchar_t path[PATH_CAP];
    WIN32_FILE_ATTRIBUTE_DATA attr;
    if (!Join(path, dir, rel) || !GetFileAttributesExW(path, GetFileExInfoStandard, &attr) ||
        (attr.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return Fail(L"cannot measure %S", rel);
    *bytes += ((uint64_t)attr.nFileSizeHigh << 32) | attr.nFileSizeLow;
    return true;
}

bool SetupPreview(const prime_methods_t *selection, uint64_t *bytes)
{
    prime_setup_plan_t plan;
    bool wow;
    g_view.error[0] = 0;
    if (!PrepareInstall(selection, g_view.in_place, &plan, &wow))
        return false;
    char state[PRIME_SETUP_STATE_CAP];
    *bytes = prime_methods_write(selection, state);
    for (int i = 0; i < g_install.count; i++) {
        const char *rel = g_install.rel[i];
        *bytes += strlen(rel) + 2; /* one CRLF-terminated manifest entry */
        if (!_stricmp(rel, PRIME_SETUP_STATE))
            continue;
        wchar_t path[PATH_CAP];
        bool keep = g_view.in_place || (!_stricmp(rel, "prime.ini") && Find(&g_owned, rel) >= 0 &&
                                        TargetPath(rel, path) && IsFile(path));
        if (!AddSize(keep ? g_target : g_package, rel, bytes))
            return false;
    }
    return true;
}

static WIN32_FILE_ATTRIBUTE_DATA g_before;

int SetupApply(const prime_methods_t *selection, bool uninstall, bool learning, bool setting_only)
{
    g_view.error[0] = g_view.warning[0] = 0;
    /* Do not apply an obsolete selection after another setup changed the target. */
    WIN32_FILE_ATTRIBUTE_DATA now;
    if (!CheckOrdinary(g_target) || !CheckOrdinary(g_manifest) ||
        g_view.tracked != IsFile(g_manifest) ||
        (g_view.tracked && (!GetFileAttributesExW(g_manifest, GetFileExInfoStandard, &now) ||
                            CompareFileTime(&now.ftLastWriteTime, &g_before.ftLastWriteTime)))) {
        Fail(L"The installation changed. Reopen PRIME Setup.");
        return 1;
    }
    if (!uninstall && setting_only)
        return SetLearning(learning) ? 0 : 1;
    int change = learning == g_view.learning ? -1 : (int)learning;
    int result = uninstall ? Uninstall() : Install(selection, g_view.in_place, change);
    g_view.restart = g_in_use != 0;
    return result;
}

static int ShowSetup(bool tracked)
{
    g_view.target = g_target;
    g_view.arch = ArchName(g_arch);
    g_view.tracked = tracked;
    if (tracked && !GetFileAttributesExW(g_manifest, GetFileExInfoStandard, &g_before)) {
        Fail(L"cannot inspect %s", g_manifest);
        return 1;
    }
    prime_setup_plan_t plan;
    prime_setup_plan(g_arch, &plan);
    g_view.existing = tracked || Find(&g_owned, plan.dll) >= 0;
    g_view.in_place = tracked && !lstrcmpiW(g_package, g_target);
    if (!ReadLearning() || (g_view.existing && !InstalledMethods(&g_view.installed)))
        return 1;
    prime_methods_t package = { 0 };
    if (!Inventory(g_view.in_place ? &g_owned : &g_data, &package) ||
        !prime_methods_catalog(&g_view.catalog, &package, &g_view.installed)) {
        Fail(L"cannot enumerate the methods in this package");
        return 1;
    }
    if (g_view.existing) {
        if (tracked)
            AddSize(g_target, PRIME_SETUP_MANIFEST, &g_view.current);
        for (int i = 0; i < g_owned.count; i++)
            AddSize(g_target, g_owned.rel[i], &g_view.current);
    }
    for (int i = 0; i < g_view.catalog.count; i++) {
        char rel[REL_CAP];
        prime_setup_method_t method = { 0 };
        const char *id = g_view.catalog.id[i];
        /* An installed-only method keeps its name but cannot be installed from this package. */
        bool in_package = prime_methods_has(&package, id);
        uint64_t *size = &g_view.bytes[i];
        bool ok = ReadMethod(id, g_view.in_place || !in_package, rel, &method) &&
                  in_package && AddSize(g_package, rel, size);
        strcpy_s(g_view.names[i], PRIME_SETUP_NAME, method.name);
        for (unsigned j = 0; ok && j < method.count; j++)
            ok = AddSize(g_package, method.path[j], size);
        g_view.available[i] = ok;
    }
    g_view.error[0] = 0;
    int code = SetupDialog(&g_view);
    if (code && !g_view.error[0])
        Fail(L"PRIME Setup could not open or complete the operation.");
    return code;
}

static void Usage(void)
{
    Print(L"PrimeSetup: install or remove the PRIME input method.\r\n\r\n"
          L"  PrimeSetup --gui [directory]      choose methods in a window\r\n"
          L"  PrimeSetup [install] [directory]   install or update (default: "
          L"%%ProgramFiles%%\\PRIME)\r\n"
          L"  PrimeSetup install --methods=pinyin,japanese [directory]   select exactly\r\n"
          L"  PrimeSetup install --add=wubi86 [directory]                add methods\r\n"
          L"  PrimeSetup --learning=on|off [directory]   change learning for all users\r\n"
          L"  Also accepted with install. Input codes and selections are stored unencrypted.\r\n"
          L"  PrimeSetup list [directory]                show installed method IDs\r\n"
          L"  PrimeSetup uninstall --methods=pinyin [directory]          remove methods\r\n"
          L"  PrimeSetup uninstall [directory]           remove PRIME\r\n\r\n"
          L"New installs include all methods. Updates keep the installed selection.\r\n"
          L"Method IDs are the file names in the methods folder without the .ini extension.\r\n"
          L"Needs administrator rights. Running programs keep the files they use; Windows\r\n"
          L"deletes the replaced ones at the next restart.");
}

/* Keep a console window that was opened for us open until a key press. */
static void PauseIfOwnConsole(void)
{
    DWORD ids[2];
    if (GetConsoleProcessList(ids, 2) != 1)
        return;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    if (!GetConsoleMode(in, &mode))
        return;
    Print(L"\r\nPress any key to close this window.");
    FlushConsoleInputBuffer(in);
    for (;;) {
        INPUT_RECORD r;
        DWORD n;
        if (!ReadConsoleInputW(in, &r, 1, &n) || n == 0)
            return;
        if (r.EventType == KEY_EVENT && r.Event.KeyEvent.bKeyDown)
            return;
    }
}

static int Run(int argc, wchar_t **argv)
{
    bool uninstall = false, list = false, add = false;
    int learning = -1; /* leave the package or existing setting intact */
    prime_methods_t requested = { 0 };
    const wchar_t *target = g_gui && argc == 3 ? argv[2] : NULL;
    for (int i = 1; !g_gui && i < argc; i++) {
        const wchar_t *a = argv[i];
        if (lstrcmpiW(a, L"/?") == 0 || lstrcmpiW(a, L"-h") == 0 || lstrcmpiW(a, L"--help") == 0 ||
            lstrcmpiW(a, L"help") == 0) {
            Usage();
            return 0;
        }
        if (i == 1 && lstrcmpiW(a, L"install") == 0)
            continue;
        if (i == 1 && lstrcmpiW(a, L"uninstall") == 0) {
            uninstall = true;
            continue;
        }
        if (i == 1 && lstrcmpiW(a, L"list") == 0) {
            list = true;
            continue;
        }
        if (!_wcsnicmp(a, L"--learning=", 11)) {
            if (list || uninstall || learning >= 0 ||
                (lstrcmpiW(a + 11, L"on") && lstrcmpiW(a + 11, L"off"))) {
                Usage();
                return 2;
            }
            learning = !lstrcmpiW(a + 11, L"on");
            continue;
        }
        if (!_wcsnicmp(a, L"--methods=", 10) || !_wcsnicmp(a, L"--add=", 6)) {
            add = !_wcsnicmp(a, L"--add=", 6);
            const wchar_t *value = a + (add ? 6 : 10);
            char csv[PRIME_SETUP_METHODS * (PRIME_SETUP_ID + 2)];
            int n = WideCharToMultiByte(CP_UTF8, 0, value, -1, csv, sizeof(csv), NULL, NULL);
            if (list || (add && uninstall) || requested.count || !n ||
                !prime_methods_parse(&requested, csv, (size_t)n - 1)) {
                Usage();
                return 2;
            }
            continue;
        }
        if (target || a[0] == L'/' || a[0] == L'-') {
            Usage();
            return 2;
        }
        target = a;
    }

    g_test = GetEnvironmentVariableW(L"PRIME_SETUP_TEST", NULL, 0) > 0;
    if (!list && !g_test && !IsAdministrator()) {
        Fail(L"installing an input method needs administrator rights (run as administrator).");
        return 1;
    }
    bool wow_process;
    g_arch = NativeArch(&wow_process);
    FindRegsvr(wow_process);

    bool have_package = FindPackage();
    bool setting_only = learning >= 0 && !requested.count && lstrcmpiW(argv[1], L"install");
    if ((g_gui || setting_only) && !target && have_package) {
        wchar_t local[PATH_CAP];
        if (Join(local, g_package, PRIME_SETUP_MANIFEST) && IsFile(local))
            target = g_package;
    }
    if (!target) {
        wchar_t pf[PATH_CAP];
        DWORD n = GetEnvironmentVariableW(L"ProgramW6432", pf, PATH_CAP);
        if (n == 0 || n >= PATH_CAP)
            n = GetEnvironmentVariableW(L"ProgramFiles", pf, PATH_CAP);
        if (n == 0 || n >= PATH_CAP) {
            Fail(L"%%ProgramFiles%% is not set; give the install directory");
            return 1;
        }
        wcscat_s(pf, PATH_CAP, L"\\PRIME");
        wcscpy_s(g_target, PATH_CAP, pf);
    } else {
        DWORD n = GetFullPathNameW(target, PATH_CAP, g_target, NULL);
        if (n == 0 || n >= PATH_CAP) {
            Fail(L"invalid directory: %s", target);
            return 1;
        }
    }
    size_t tn = wcslen(g_target);
    while (tn > 3 && g_target[tn - 1] == L'\\')
        g_target[--tn] = 0;
    if (tn <= 3) {
        Fail(L"PRIME cannot be installed in the root of a drive: %s", g_target);
        return 1;
    }
    if (!Join(g_manifest, g_target, PRIME_SETUP_MANIFEST) || !CheckOrdinary(g_target) ||
        !CheckOrdinary(g_manifest))
        return 1;

    if (setting_only)
        return ReadManifest() && SetLearning(learning != 0) ? 0 : 1;

    /* The package is needed to install, and to recognise earlier installs. */
    if (!have_package && !uninstall && !list) {
        Fail(L"prime.ini not found next to PrimeSetup.exe or in its parent directory");
        return 1;
    }
    bool tracked = IsFile(g_manifest);
    if (have_package && (!tracked || (!list && !uninstall)) && !ScanPackage(g_package, "", 0))
        return 1;

    if (tracked ? !ReadManifest() : !AdoptLegacy())
        return 1;
    if (g_gui)
        return ShowSetup(tracked);
    if (uninstall && !requested.count)
        return Uninstall();

    prime_methods_t methods = { 0 };
    if (list || uninstall || add || !requested.count) {
        if (!InstalledMethods(&methods))
            return 1;
    }
    if (list) {
        for (int i = 0; i < methods.count; i++)
            Print(L"%S", methods.id[i]);
        if (!methods.count)
            Print(L"No PRIME methods installed.");
        return 0;
    }
    if (uninstall) {
        /* A stale or edited selection must not turn a partial removal into
         * a full uninstall. The manifest still owns every installed method. */
        prime_methods_t owned;
        if (!Inventory(&g_owned, &owned))
            return 1;
        for (int i = 0; i < methods.count; i++) {
            if (owned.count != methods.count || !prime_methods_has(&owned, methods.id[i])) {
                Fail(L"selection and manifest disagree; reinstall to repair");
                return 1;
            }
        }
        for (int i = 0; i < requested.count; i++) {
            if (!prime_methods_has(&methods, requested.id[i])) {
                Fail(L"method not installed: %S", requested.id[i]);
                return 1;
            }
        }
        prime_methods_t keep = { 0 };
        for (int i = 0; i < methods.count; i++) {
            const char *id = methods.id[i];
            if (!prime_methods_has(&requested, id))
                prime_methods_add(&keep, id, strlen(id));
        }
        if (!keep.count)
            return Uninstall();
        /* A legacy DLL registers all profiles. Upgrade it from the package
         * on the first selection change. */
        bool legacy = Find(&g_owned, PRIME_SETUP_STATE) < 0;
        if (legacy && tracked && (!have_package || !ScanPackage(g_package, "", 0))) {
            Fail(L"upgrading a legacy installation requires the full package");
            return 1;
        }
        return Install(&keep, !legacy, -1);
    }
    if (add) {
        for (int i = 0; i < requested.count; i++) {
            const char *id = requested.id[i];
            if (!prime_methods_add(&methods, id, strlen(id))) {
                Fail(L"too many methods");
                return 1;
            }
        }
    } else if (requested.count) {
        methods = requested;
    } else if ((!tracked || !methods.count) && !Inventory(&g_data, &methods)) {
        return 1;
    }
    return Install(&methods, false, learning);
}

int wmain(int argc, wchar_t **argv)
{
    /* Explorer creates a console just for us. Preserve the no-argument CLI
     * when started from a terminal or with redirected streams. */
    DWORD ids[2], mode;
    bool own = GetConsoleProcessList(ids, 2) == 1 &&
               GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) &&
               GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode);
    g_gui = (argc == 1 && own) || (argc > 1 && !lstrcmpiW(argv[1], L"--gui"));
    if (g_gui && (argc > 3 || (argc == 3 && (argv[2][0] == L'-' || argv[2][0] == L'/')))) {
        g_gui = false;
        Usage();
        return 2;
    }
    if (g_gui && own)
        FreeConsole();
    int code = Run(argc, argv);
    if (!g_gui)
        PauseIfOwnConsole();
    else if (code)
        MessageBoxW(NULL, g_view.error, L"PRIME Setup", MB_OK | MB_ICONERROR);
    return code;
}
