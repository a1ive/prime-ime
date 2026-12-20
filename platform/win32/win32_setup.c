/* SPDX-License-Identifier: MPL-2.0 */
#include "win32_setup.h"
#include "prime_ini.h"

#include <string.h>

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
        if (eq_nocase(path, len, "installed.ini"))
            return PRIME_SETUP_GENERATED;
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

bool prime_methods_has(const prime_methods_t *set, const char *id)
{
    for (int i = 0; i < set->count; i++)
        if (eq_nocase(id, strlen(id), set->id[i]))
            return true;
    return false;
}

bool prime_methods_add(prime_methods_t *set, const char *id, size_t len)
{
    char key[PRIME_SETUP_ID];
    if (!len || len >= sizeof(key))
        return false;
    for (size_t i = 0; i < len; i++) {
        if (!name_char(id[i]) || id[i] == '.')
            return false;
        key[i] = lower(id[i]);
    }
    key[len] = 0;
    if (prime_methods_has(set, key))
        return true;
    if (set->count == PRIME_SETUP_METHODS)
        return false;
    memcpy(set->id[set->count++], key, len + 1);
    return true;
}

bool prime_methods_parse(prime_methods_t *set, const char *csv, size_t len)
{
    set->count = 0;
    size_t pos = 0;
    for (;;) {
        while (pos < len && (csv[pos] == ' ' || csv[pos] == '\t'))
            pos++;
        size_t start = pos;
        while (pos < len && csv[pos] != ',')
            pos++;
        size_t end = pos;
        while (end > start && (csv[end - 1] == ' ' || csv[end - 1] == '\t'))
            end--;
        if (!prime_methods_add(set, csv + start, end - start))
            return false;
        if (pos == len)
            return true;
        pos++;
    }
}

static bool read_selection(void *user, prime_span_t section, prime_span_t key,
                           prime_span_t value, unsigned line)
{
    (void)line;
    prime_methods_t *set = user;
    if (set->count || !prime_span_eq(section, "installation") ||
        !prime_span_eq(key, "methods") || !prime_methods_parse(set, value.ptr, value.len)) {
        set->count = 0;
        return false;
    }
    return true;
}

bool prime_methods_read(prime_methods_t *set, const char *ini, size_t len)
{
    set->count = 0;
    return prime_ini_parse(ini, len, read_selection, set, NULL) == PRIME_OK && set->count > 0;
}

size_t prime_methods_write(const prime_methods_t *set, char buf[PRIME_SETUP_STATE_CAP])
{
    static const char header[] = "[installation]\r\nmethods = ";
    size_t n = sizeof(header) - 1;
    memcpy(buf, header, n);
    for (int i = 0; i < set->count; i++) {
        if (i)
            buf[n++] = ',';
        size_t len = strlen(set->id[i]);
        memcpy(buf + n, set->id[i], len);
        n += len;
    }
    memcpy(buf + n, "\r\n", 3);
    return n + 2;
}

bool prime_methods_catalog(prime_methods_t *out, const prime_methods_t *package,
                           const prime_methods_t *installed)
{
    *out = *package;
    for (int i = 0; i < installed->count; i++) {
        const char *id = installed->id[i];
        if (!prime_methods_add(out, id, strlen(id)))
            return false;
    }
    /* A stable order, with the full dictionary before its lite variant. */
    for (int i = 1; i < out->count; i++) {
        char id[PRIME_SETUP_ID];
        memcpy(id, out->id[i], sizeof(id));
        int j = i;
        while (j && strcmp(id, out->id[j - 1]) < 0) {
            memcpy(out->id[j], out->id[j - 1], sizeof(id));
            j--;
        }
        memcpy(out->id[j], id, sizeof(id));
    }
    return true;
}

/* Both registration and engine creation use the configured order. A package
 * with just one Japanese dictionary can satisfy either Japanese spelling. */
static bool filter_profile(prime_methods_t *out, const char *configured,
                           const prime_methods_t *installed)
{
    out->count = 0;
    const char *p = configured;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\t')
            p++;
        if (!*p)
            break;
        const char *start = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t')
            p++;
        size_t len = (size_t)(p - start);
        if (len >= PRIME_SETUP_ID)
            continue;
        char id[PRIME_SETUP_ID];
        memcpy(id, start, len);
        id[len] = 0;
        const char *use = id;
        if (installed && !prime_methods_has(installed, id)) {
            if (eq_nocase(id, len, "japanese"))
                use = "japanese-lite";
            else if (eq_nocase(id, len, "japanese-lite"))
                use = "japanese";
            else
                continue;
            if (!prime_methods_has(installed, use))
                continue;
        }
        if (!prime_methods_add(out, use, strlen(use)))
            return false;
    }
    return out->count > 0;
}

const char *const prime_profile_keys[PRIME_PROFILE_COUNT] = {
    "zh_CN", "zh_TW", "zh_HK", "ja_JP", "ko_KR"
};

typedef struct {
    char methods[PRIME_PROFILE_COUNT][256];
} profile_config_t;

static bool profile_config(void *user, prime_span_t section, prime_span_t key,
                           prime_span_t value, unsigned line)
{
    (void)line;
    profile_config_t *cfg = user;
    if (prime_span_eq(section, "windows")) {
        for (int i = 0; i < PRIME_PROFILE_COUNT; i++) {
            if (prime_span_eq(key, prime_profile_keys[i])) {
                size_t n = value.len < sizeof(cfg->methods[i]) ? value.len : 0;
                memcpy(cfg->methods[i], value.ptr, n);
                cfg->methods[i][n] = 0;
            }
        }
    }
    return true;
}

unsigned prime_methods_profiles(const char *ini, size_t len, const prime_methods_t *installed,
                                prime_methods_t profiles[PRIME_PROFILE_COUNT])
{
    profile_config_t cfg = { {
        "pinyin, wubi86, wubi_pinyin, flypy, mspy", "bopomofo, cangjie5", "jyutping, cangjie5, quick5", "japanese", "hangul2"
    } };
    prime_ini_parse(ini, len, profile_config, &cfg, NULL);
    unsigned mask = 0;
    for (int i = 0; i < PRIME_PROFILE_COUNT; i++)
        if (filter_profile(&profiles[i], cfg.methods[i], installed))
            mask |= 1u << i;
    return mask;
}

typedef struct {
    prime_span_t id, engine, dictionary, table;
} method_config_t;

static bool method_config(void *user, prime_span_t section, prime_span_t key,
                          prime_span_t value, unsigned line)
{
    (void)line;
    method_config_t *cfg = user;
    if (prime_span_eq(section, "method")) {
        if (prime_span_eq(key, "id"))
            cfg->id = value;
        else if (prime_span_eq(key, "engine"))
            cfg->engine = value;
        else if (prime_span_eq(key, "dictionary"))
            cfg->dictionary = value;
        else if (prime_span_eq(key, "table_dictionary"))
            cfg->table = value;
    }
    return true;
}

static bool dict_path(prime_span_t d, char *path, size_t cap)
{
    if (d.len >= cap || d.len <= 10 || !eq_nocase(d.ptr, 5, "dict/") ||
        !eq_nocase(d.ptr + d.len - 5, 5, ".dict"))
        return false;
    memcpy(path, d.ptr, d.len);
    path[4] = '\\';
    path[d.len] = 0;
    return prime_setup_classify(path, d.len) == PRIME_SETUP_DATA;
}

bool prime_method_dictionaries(const char *ini, size_t len, const char *id,
                               prime_method_files_t *files)
{
    method_config_t cfg = { 0 };
    files->count = 0;
    if (prime_ini_parse(ini, len, method_config, &cfg, NULL) != PRIME_OK ||
        !prime_span_eq(cfg.id, id) || !cfg.engine.len)
        return false;
    bool mixed = prime_span_eq(cfg.engine, "mixed");
    if (mixed != (cfg.table.len != 0))
        return false;
    if (!cfg.dictionary.len)
        return prime_span_eq(cfg.engine, "hangul");
    if (!dict_path(cfg.dictionary, files->path[0], sizeof(files->path[0])))
        return false;
    if (mixed && (!dict_path(cfg.table, files->path[1], sizeof(files->path[1])) ||
                  !strcmp(files->path[0], files->path[1])))
        return false;
    files->count = mixed ? 2 : 1;
    return true;
}
