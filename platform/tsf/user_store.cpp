/* SPDX-License-Identifier: MPL-2.0 */
/* Per-account, per-method files. The stable lock file survives replacement
 * of the dictionary, works across sessions and needs no global namespace. */
#include "tsf.h"

namespace prime_tsf {

struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~Handle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

bool InitUserStore(Engine *engine)
{
    Handle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.h))
        return false;
    DWORD bytes, container = 0;
    if (!GetTokenInformation(token.h, TokenIsAppContainer, &container, sizeof(container), &bytes)
        && GetLastError() != ERROR_INVALID_PARAMETER) /* Windows 7 */
        return false;
    if (container)
        return false;
    /* Neither read personal suggestions in a sandbox nor write through
     * user-controlled paths from an elevated process. */
    alignas(TOKEN_MANDATORY_LABEL) BYTE label[sizeof(TOKEN_MANDATORY_LABEL) +
                                              SECURITY_MAX_SID_SIZE];
    if (!GetTokenInformation(token.h, TokenIntegrityLevel, label, sizeof(label), &bytes))
        return false;
    PSID sid = ((TOKEN_MANDATORY_LABEL *)label)->Label.Sid;
    DWORD level = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    if (level < SECURITY_MANDATORY_MEDIUM_RID || level >= SECURITY_MANDATORY_HIGH_RID)
        return false;
    /* Do not redirect an existing journal if the host later changes its
     * environment. Reject missing, relative, UNC and overlong paths. */
    engine->cached_method = PRIME_METHOD_NONE;
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", engine->user_dir, MAX_PATH);
    return n >= 3 && n < MAX_PATH - 54 && engine->user_dir[1] == L':' &&
           engine->user_dir[2] == L'\\';
}

bool UserThreadAllowed()
{
    Handle thread;
    return !OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &thread.h) &&
           GetLastError() == ERROR_NO_TOKEN;
}

static bool Directory(const wchar_t *path)
{
    DWORD attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        if (!CreateDirectoryW(path, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            return false;
        attr = GetFileAttributesW(path);
    }
    return (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ==
           FILE_ATTRIBUTE_DIRECTORY;
}

static bool Replace(const wchar_t *path, const void *data, DWORD size)
{
    wchar_t tmp[MAX_PATH];
    if (_snwprintf_s(tmp, MAX_PATH, _TRUNCATE, L"%s.tmp", path) < 0)
        return false;
    /* A leftover temporary file was never committed. Never open an existing
     * link for writing, even after a crash. */
    if (!DeleteFileW(tmp) && GetLastError() != ERROR_FILE_NOT_FOUND)
        return false;
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    bool ok = WriteFile(f, data, size, &written, nullptr) && written == size && FlushFileBuffers(f);
    CloseHandle(f);
    if (ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(tmp);
    return false;
}

static bool SameFile(const BY_HANDLE_FILE_INFORMATION &a, const BY_HANDLE_FILE_INFORMATION &b)
{
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow &&
           a.nFileSizeLow == b.nFileSizeLow &&
           CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) == 0;
}

/* The method ID was validated by the core. No TSF or file calls under
 * CoreGuard. A busy writer defers the sync to the next input or focus event. */
bool SyncUser(Engine *engine, uint32_t index, bool closing)
{
    if (!engine || !engine->learning || !UserThreadAllowed())
        return false;
    prime_engine_t *e = engine->engine;
    prime_method_info_t info;
    {
        CoreGuard g;
        if (prime_engine_method_info(e, index, &info) != PRIME_OK)
            return false;
    }
    wchar_t dir[MAX_PATH], path[MAX_PATH], lock[MAX_PATH];
    wcscpy_s(dir, engine->user_dir);
    if (wcscat_s(dir, L"\\PRIME") || !Directory(dir) ||
        wcscat_s(dir, L"\\user") || !Directory(dir) ||
        _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\%S.dict", dir, info.id) < 0 ||
        _snwprintf_s(lock, MAX_PATH, _TRUNCATE, L"%s.lock", path) < 0)
        return false;
    Handle guard;
    for (int tries = 0;; tries++) {
        guard.h = CreateFileW(lock, GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                              FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (guard.h != INVALID_HANDLE_VALUE)
            break;
        if (GetLastError() != ERROR_SHARING_VIOLATION || tries >= 10)
            return false;
        if (!closing)
            return true; /* use the current snapshot; retain any pending picks */
        Sleep(2);
    }

    BY_HANDLE_FILE_INFORMATION stamp = {};
    void *data = nullptr;
    {
        Handle file;
        file.h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file.h == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_FILE_NOT_FOUND)
                return false;
        } else if (GetFileType(file.h) != FILE_TYPE_DISK ||
                   !GetFileInformationByHandle(file.h, &stamp) ||
                   (stamp.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                   stamp.nFileSizeHigh || !stamp.nFileSizeLow ||
                   stamp.nFileSizeLow > 3 * 1024 * 1024) {
            return false;
        }
        {
            CoreGuard g;
            if (!prime_engine_method_dirty(e, index) && engine->cached_method == index &&
                SameFile(stamp, engine->cached_file))
                return true;
        }
        if (stamp.nFileSizeLow) {
            data = HeapAlloc(GetProcessHeap(), 0, stamp.nFileSizeLow);
            DWORD got;
            if (!data || !ReadFile(file.h, data, stamp.nFileSizeLow, &got, nullptr) ||
                got != stamp.nFileSizeLow) {
                if (data)
                    HeapFree(GetProcessHeap(), 0, data);
                return false;
            }
        }
    }

    const void *image = nullptr;
    size_t size = 0;
    prime_status_t st;
    {
        CoreGuard g;
        st = prime_engine_merge_user(e, index, data, stamp.nFileSizeLow, &image, &size);
        engine->cached_method = st == PRIME_OK && !image ? index : PRIME_METHOD_NONE;
        engine->cached_file = stamp;
    }
    if (data)
        HeapFree(GetProcessHeap(), 0, data);
    if (!image)
        return st == PRIME_OK;
    bool ok = Replace(path, image, (DWORD)size);
    {
        CoreGuard g;
        prime_engine_finish_user(e, index, ok);
    }
    return ok;
}

void SaveUsers(Engine *engine, bool closing)
{
    if (!engine || !engine->learning)
        return;
    uint32_t count;
    {
        CoreGuard g;
        if (!prime_engine_user_dirty(engine->engine))
            return;
        count = prime_engine_method_count(engine->engine);
    }
    for (uint32_t i = 0; i < count; i++) {
        {
            CoreGuard g;
            if (!prime_engine_method_dirty(engine->engine, i))
                continue;
        }
        SyncUser(engine, i, closing);
    }
}

} // namespace prime_tsf
