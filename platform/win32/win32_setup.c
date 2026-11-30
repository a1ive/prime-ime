/* SPDX-License-Identifier: MPL-2.0 */
#include "win32_setup.h"

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool eq_nocase(const char *s, size_t len, const char *lit)
{
    size_t i = 0;
    for (; i < len && lit[i]; i++)
        if (lower(s[i]) != lit[i])
            return false;
    return i == len && !lit[i];
}

static bool name_char(char c)
{
    c = lower(c);
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}

/* [a-z0-9_][a-z0-9_.-]*\.(dict|bin|ini|txt), without case. */
static bool data_name(const char *s, size_t len)
{
    if (len == 0 || s[0] == '.' || s[0] == '-')
        return false;
    for (size_t i = 0; i < len; i++)
        if (!name_char(s[i]))
            return false;
    static const char *const ext[] = { ".dict", ".bin", ".ini", ".txt" };
    for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
        size_t n = 0;
        while (ext[i][n])
            n++;
        if (len > n && eq_nocase(s + len - n, n, ext[i]))
            return true;
    }
    return false;
}

prime_setup_kind_t prime_setup_classify(const char *path, size_t len)
{
    size_t slash = len;
    for (size_t i = 0; i < len; i++) {
        if (path[i] == '\\') {
            if (slash != len)
                return PRIME_SETUP_INVALID; /* one directory level at most */
            slash = i;
        }
    }
    if (slash == len) {
        if (eq_nocase(path, len, "primetsf.dll"))
            return PRIME_SETUP_DLL;
        if (eq_nocase(path, len, "primesetup.exe"))
            return PRIME_SETUP_EXE;
        if (eq_nocase(path, len, "prime.ini") || eq_nocase(path, len, "notepad.ini"))
            return PRIME_SETUP_DATA;
        return PRIME_SETUP_INVALID;
    }
    const char *dir = path, *name = path + slash + 1;
    size_t dir_len = slash, name_len = len - slash - 1;
    if (eq_nocase(dir, dir_len, "x86") || eq_nocase(dir, dir_len, "arm64")) {
        if (eq_nocase(name, name_len, "primetsf.dll"))
            return PRIME_SETUP_DLL;
        if (eq_nocase(name, name_len, "primesetup.exe"))
            return PRIME_SETUP_EXE;
        return PRIME_SETUP_INVALID;
    }
    static const char *const dirs[] = { "dict", "fonts", "layouts", "licenses", "methods" };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        if (eq_nocase(dir, dir_len, dirs[i]))
            return data_name(name, name_len) ? PRIME_SETUP_DATA : PRIME_SETUP_INVALID;
    return PRIME_SETUP_INVALID;
}

bool prime_setup_next_line(const char *buf, size_t len, size_t *pos, const char **line,
                           size_t *line_len)
{
    size_t p = *pos;
    if (p == 0 && len >= 3 && (uint8_t)buf[0] == 0xef && (uint8_t)buf[1] == 0xbb &&
        (uint8_t)buf[2] == 0xbf)
        p = 3;
    while (p < len) {
        size_t start = p;
        while (p < len && buf[p] != '\n' && buf[p] != '\r')
            p++;
        size_t end = p;
        while (p < len && (buf[p] == '\n' || buf[p] == '\r'))
            p++;
        if (end > start) {
            *line = buf + start;
            *line_len = end - start;
            *pos = p;
            return true;
        }
    }
    *pos = p;
    return false;
}

void prime_setup_plan(prime_setup_arch_t arch, prime_setup_plan_t *plan)
{
    switch (arch) {
    case PRIME_SETUP_X86:
        plan->dll = "x86\\PrimeTsf.dll";
        plan->setup = "x86\\PrimeSetup.exe";
        plan->wow_dll = NULL;
        break;
    case PRIME_SETUP_ARM64:
        plan->dll = "arm64\\PrimeTsf.dll";
        plan->setup = "arm64\\PrimeSetup.exe";
        plan->wow_dll = "x86\\PrimeTsf.dll";
        break;
    default:
        plan->dll = "PrimeTsf.dll";
        plan->setup = "PrimeSetup.exe";
        plan->wow_dll = "x86\\PrimeTsf.dll";
        break;
    }
}

bool prime_setup_dll_is_wow(prime_setup_arch_t arch, const char *path, size_t len)
{
    return arch != PRIME_SETUP_X86 && eq_nocase(path, len, "x86\\primetsf.dll");
}
